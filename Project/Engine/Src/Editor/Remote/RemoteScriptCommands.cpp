#include "pch.h"
#include "RemoteCommandSupport.h"

#include "EngineSystem/EngineSystem.h"
#include "EngineSystem/PlaybackState.h"
#include "GameObject/GameObjectManager.h"
#include "Script/ScriptComponent.h"
#include "Script/ScriptHost.h"
#include "Script/ScriptSubsystem.h"

#include <angelscript.h>

#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <vector>

namespace CoreEngine::Editor
{
    namespace
    {
        using json = nlohmann::json;

        /// @brief 引数と戻り値に使える型
        enum class ValueKind
        {
            Bool,
            Int8, Int16, Int32, Int64,
            UInt8, UInt16, UInt32, UInt64,
            Float, Double,
            String,
            Enum,
            Unsupported,
        };

        ValueKind KindOf(asIScriptEngine& engine, int typeId, int stringTypeId)
        {
            switch (typeId) {
            case asTYPEID_BOOL:   return ValueKind::Bool;
            case asTYPEID_INT8:   return ValueKind::Int8;
            case asTYPEID_INT16:  return ValueKind::Int16;
            case asTYPEID_INT32:  return ValueKind::Int32;
            case asTYPEID_INT64:  return ValueKind::Int64;
            case asTYPEID_UINT8:  return ValueKind::UInt8;
            case asTYPEID_UINT16: return ValueKind::UInt16;
            case asTYPEID_UINT32: return ValueKind::UInt32;
            case asTYPEID_UINT64: return ValueKind::UInt64;
            case asTYPEID_FLOAT:  return ValueKind::Float;
            case asTYPEID_DOUBLE: return ValueKind::Double;
            default: break;
            }
            if (stringTypeId != 0 && typeId == stringTypeId) {
                return ValueKind::String;
            }
            if ((typeId & asTYPEID_MASK_OBJECT) == 0) {
                const asITypeInfo* const type = engine.GetTypeInfoById(typeId);
                if (type && (type->GetFlags() & asOBJ_ENUM) != 0) {
                    return ValueKind::Enum;
                }
            }
            return ValueKind::Unsupported;
        }

        bool IsReference(asDWORD flags)
        {
            return (flags & asTM_INOUTREF) != 0;
        }

        /// @brief 引数に渡せる型か（string は値か const &in、ほかは値だけ）
        bool IsSupportedParameter(ValueKind kind, asDWORD flags)
        {
            if (kind == ValueKind::Unsupported) {
                return false;
            }
            if (!IsReference(flags)) {
                return true;
            }
            return kind == ValueKind::String && (flags & asTM_INOUTREF) == asTM_INREF;
        }

        /// @brief 戻り値に返せる型か（string は値か参照、ほかは値だけ）
        bool IsSupportedReturn(int typeId, ValueKind kind, asDWORD flags)
        {
            if (typeId == asTYPEID_VOID) {
                return true;
            }
            if (kind == ValueKind::Unsupported) {
                return false;
            }
            return !IsReference(flags) || kind == ValueKind::String;
        }

        std::string Declaration(const asIScriptFunction& function)
        {
            const char* const text = function.GetDeclaration(true, true, true);
            return text ? text : function.GetName();
        }

        /// @brief 名前と引数の数が合う関数を 1 つ選ぶ
        /// @param candidates 名前が合う関数
        /// @param error 選べないときの理由を受け取る
        asIScriptFunction* PickOverload(const std::vector<asIScriptFunction*>& candidates, size_t argumentCount,
                                        const std::string& name, std::string& error)
        {
            if (candidates.empty()) {
                error = std::format("関数 {} がありません", name);
                return nullptr;
            }
            std::vector<asIScriptFunction*> matched;
            for (asIScriptFunction* const function : candidates) {
                if (function->GetParamCount() == argumentCount) {
                    matched.push_back(function);
                }
            }
            if (matched.size() == 1) {
                return matched.front();
            }
            std::string list;
            for (const asIScriptFunction* const function : matched.empty() ? candidates : matched) {
                list += list.empty() ? "" : " / ";
                list += Declaration(*function);
            }
            error = matched.empty()
                ? std::format("{} の引数の数（{} 個）が合う関数がありません: {}", name, argumentCount, list)
                : std::format("{} は引数の数が同じものが 2 つ以上あり、選べません: {}", name, list);
            return nullptr;
        }

        bool MatchesName(const asIScriptFunction& function, const std::string& name)
        {
            const char* const own = function.GetName();
            if (!own) {
                return false;
            }
            if (name == own) {
                return true;
            }
            const char* const space = function.GetNamespace();
            return space && space[0] != '\0' && name == std::format("{}::{}", space, own);
        }

        /// @brief JSON の整数を範囲を確かめて読む
        bool ReadInteger(const json& value, int64_t minimum, uint64_t maximum, int64_t& signedOut, uint64_t& unsignedOut)
        {
            if (value.is_number_unsigned()) {
                unsignedOut = value.get<uint64_t>();
                signedOut = static_cast<int64_t>(unsignedOut);
                return unsignedOut <= maximum;
            }
            if (value.is_number_integer()) {
                signedOut = value.get<int64_t>();
                unsignedOut = static_cast<uint64_t>(signedOut);
                return signedOut >= minimum && (signedOut < 0 || static_cast<uint64_t>(signedOut) <= maximum);
            }
            if (value.is_number_float()) {
                const double number = value.get<double>();
                if (!std::isfinite(number) || std::trunc(number) != number) {
                    return false;
                }
                if (number < 0.0) {
                    signedOut = static_cast<int64_t>(number);
                    unsignedOut = static_cast<uint64_t>(signedOut);
                    return number >= static_cast<double>(minimum);
                }
                if (number > static_cast<double>(maximum)) {
                    return false;
                }
                unsignedOut = static_cast<uint64_t>(number);
                signedOut = static_cast<int64_t>(unsignedOut);
                return true;
            }
            return false;
        }

        template <typename T>
        bool ReadIntegerOf(const json& value, int64_t& signedOut, uint64_t& unsignedOut)
        {
            const int64_t minimum = std::numeric_limits<T>::is_signed ? static_cast<int64_t>(std::numeric_limits<T>::min()) : 0;
            return ReadInteger(value, minimum, static_cast<uint64_t>(std::numeric_limits<T>::max()), signedOut, unsignedOut);
        }

        /// @brief 列挙の値を数か名前で読む
        bool ReadEnum(const json& value, const asITypeInfo* type, int64_t& out)
        {
            if (value.is_string() && type) {
                const std::string name = value.get<std::string>();
                for (asUINT i = 0; i < type->GetEnumValueCount(); ++i) {
                    int number = 0;
                    const char* const valueName = type->GetEnumValueByIndex(i, &number);
                    if (valueName && name == valueName) {
                        out = number;
                        return true;
                    }
                }
                return false;
            }
            uint64_t unused = 0;
            return ReadIntegerOf<int32_t>(value, out, unused);
        }

        /// @brief 型に合わせて読み取った引数 1 つ
        struct PreparedArgument
        {
            ValueKind kind = ValueKind::Unsupported;
            uint64_t bits = 0;  ///< 整数・bool・列挙の値（符号つきは 2 の補数のまま）
            float single = 0.0f;
            double real = 0.0;
            std::string text;
        };

        /// @brief JSON の値を引数の型に合わせて読む
        /// @param error 読めないときの理由を受け取る
        bool PrepareArgument(asIScriptEngine& engine, asUINT index, int typeId, ValueKind kind, const json& value,
                             PreparedArgument& out, std::string& error)
        {
            int64_t signedValue = 0;
            uint64_t unsignedValue = 0;
            const auto wrongType = [&](const char* expected) {
                error = std::format("引数 {} は{}で渡してください（渡した値 {}）", index + 1, expected, value.dump());
                return false;
            };
            out.kind = kind;
            switch (kind) {
            case ValueKind::Bool:
                if (!value.is_boolean()) return wrongType(" true か false ");
                out.bits = value.get<bool>() ? 1 : 0;
                return true;
            case ValueKind::Int8:
                if (!ReadIntegerOf<int8_t>(value, signedValue, unsignedValue)) return wrongType(" int8 の範囲の整数");
                out.bits = static_cast<uint64_t>(signedValue);
                return true;
            case ValueKind::Int16:
                if (!ReadIntegerOf<int16_t>(value, signedValue, unsignedValue)) return wrongType(" int16 の範囲の整数");
                out.bits = static_cast<uint64_t>(signedValue);
                return true;
            case ValueKind::Int32:
                if (!ReadIntegerOf<int32_t>(value, signedValue, unsignedValue)) return wrongType(" int の範囲の整数");
                out.bits = static_cast<uint64_t>(signedValue);
                return true;
            case ValueKind::Int64:
                if (!ReadIntegerOf<int64_t>(value, signedValue, unsignedValue)) return wrongType(" int64 の範囲の整数");
                out.bits = static_cast<uint64_t>(signedValue);
                return true;
            case ValueKind::UInt8:
                if (!ReadIntegerOf<uint8_t>(value, signedValue, unsignedValue)) return wrongType(" uint8 の範囲の整数");
                out.bits = unsignedValue;
                return true;
            case ValueKind::UInt16:
                if (!ReadIntegerOf<uint16_t>(value, signedValue, unsignedValue)) return wrongType(" uint16 の範囲の整数");
                out.bits = unsignedValue;
                return true;
            case ValueKind::UInt32:
                if (!ReadIntegerOf<uint32_t>(value, signedValue, unsignedValue)) return wrongType(" uint の範囲の整数");
                out.bits = unsignedValue;
                return true;
            case ValueKind::UInt64:
                if (!ReadIntegerOf<uint64_t>(value, signedValue, unsignedValue)) return wrongType(" uint64 の範囲の整数");
                out.bits = unsignedValue;
                return true;
            case ValueKind::Float:
                if (!value.is_number()) return wrongType("数");
                out.single = value.get<float>();
                return true;
            case ValueKind::Double:
                if (!value.is_number()) return wrongType("数");
                out.real = value.get<double>();
                return true;
            case ValueKind::String:
                if (!value.is_string()) return wrongType("文字列");
                out.text = value.get<std::string>();
                return true;
            case ValueKind::Enum:
                if (!ReadEnum(value, engine.GetTypeInfoById(typeId), signedValue)) return wrongType("列挙の値の名前か整数");
                out.bits = static_cast<uint64_t>(signedValue);
                return true;
            case ValueKind::Unsupported:
                break;
            }
            error = std::format("引数 {} の型は渡せません", index + 1);
            return false;
        }

        /// @brief 読み取った引数をコンテキストへ積む
        int PushArgument(asIScriptContext& context, asUINT index, PreparedArgument& argument)
        {
            switch (argument.kind) {
            case ValueKind::Bool:
            case ValueKind::Int8:
            case ValueKind::UInt8:
                return context.SetArgByte(index, static_cast<asBYTE>(argument.bits));
            case ValueKind::Int16:
            case ValueKind::UInt16:
                return context.SetArgWord(index, static_cast<asWORD>(argument.bits));
            case ValueKind::Int32:
            case ValueKind::UInt32:
            case ValueKind::Enum:
                return context.SetArgDWord(index, static_cast<asDWORD>(argument.bits));
            case ValueKind::Int64:
            case ValueKind::UInt64:
                return context.SetArgQWord(index, static_cast<asQWORD>(argument.bits));
            case ValueKind::Float:
                return context.SetArgFloat(index, argument.single);
            case ValueKind::Double:
                return context.SetArgDouble(index, argument.real);
            case ValueKind::String:
                return context.SetArgObject(index, &argument.text);
            case ValueKind::Unsupported:
                break;
            }
            return asINVALID_ARG;
        }

        json ReadReturn(asIScriptContext& context, int typeId, ValueKind kind, asDWORD flags)
        {
            if (typeId == asTYPEID_VOID) {
                return nullptr;
            }
            switch (kind) {
            case ValueKind::Bool:   return context.GetReturnByte() != 0;
            case ValueKind::Int8:   return static_cast<int8_t>(context.GetReturnByte());
            case ValueKind::Int16:  return static_cast<int16_t>(context.GetReturnWord());
            case ValueKind::Int32:  return static_cast<int32_t>(context.GetReturnDWord());
            case ValueKind::Enum:   return static_cast<int32_t>(context.GetReturnDWord());
            case ValueKind::Int64:  return static_cast<int64_t>(context.GetReturnQWord());
            case ValueKind::UInt8:  return static_cast<uint8_t>(context.GetReturnByte());
            case ValueKind::UInt16: return static_cast<uint16_t>(context.GetReturnWord());
            case ValueKind::UInt32: return static_cast<uint32_t>(context.GetReturnDWord());
            case ValueKind::UInt64: return static_cast<uint64_t>(context.GetReturnQWord());
            case ValueKind::Float:  return ShortestDouble(context.GetReturnFloat());
            case ValueKind::Double: return context.GetReturnDouble();
            case ValueKind::String: {
                const void* const address = IsReference(flags) ? context.GetReturnAddress() : context.GetReturnObject();
                return address ? json(*static_cast<const std::string*>(address)) : json(nullptr);
            }
            case ValueKind::Unsupported: break;
            }
            return nullptr;
        }

        /// @brief オブジェクトを名前か番号で探す
        GameObject* FindTarget(const GameObjectManager& objects, const std::string& key)
        {
            const ObjectId id = ObjectId::FromString(key);
            if (id.IsValid()) {
                if (GameObject* const object = objects.FindObject(id)) {
                    return object;
                }
            }
            return objects.FindObjectByName(key);
        }
    }

    RemoteOutcome RunScriptCall(RemoteCommandContext& context, const nlohmann::json& arguments)
    {
        RemoteArguments args(arguments);
        const std::string functionName = args.RequiredString("function");
        const std::string objectKey = args.String("object");
        const std::string componentName = args.String("component");
        if (args.HasError()) {
            return RemoteReply::Fail(args.Error());
        }
        const json* const argumentNode = args.Find("args");
        if (argumentNode && !argumentNode->is_array()) {
            return RemoteReply::Fail("引数 args は配列で渡してください（例 [1, \"名前\"]）");
        }
        const json argumentList = argumentNode ? *argumentNode : json::array();

        if (!PlaybackStateManager::GetInstance().IsInPlayMode()) {
            return RemoteReply::Fail("script.call は再生中か一時停止中だけ使えます（先に play）");
        }
        ScriptSubsystem* const subsystem = context.engine ? context.engine->GetSubsystem<ScriptSubsystem>() : nullptr;
        ScriptHost* const host = subsystem ? subsystem->GetHost() : nullptr;
        asIScriptModule* const module = host ? host->GetModule() : nullptr;
        if (!module) {
            return RemoteReply::Fail("スクリプトがコンパイルできていません（Console のエラーを直してから）");
        }
        asIScriptEngine& engine = *module->GetEngine();

        json body = json::object();
        asIScriptObject* target = nullptr;
        std::vector<asIScriptFunction*> candidates;
        if (objectKey.empty()) {
            for (asUINT i = 0; i < module->GetFunctionCount(); ++i) {
                asIScriptFunction* const function = module->GetFunctionByIndex(i);
                if (function && MatchesName(*function, functionName)) {
                    candidates.push_back(function);
                }
            }
        } else {
            std::string error;
            const GameObjectManager* const objects = FindRemoteObjectManager(context, error);
            if (!objects) {
                return RemoteReply::Fail(error);
            }
            GameObject* const object = FindTarget(*objects, objectKey);
            if (!object || object->IsMarkedForDestroy()) {
                return RemoteReply::Fail(std::format("そのオブジェクトはありません: {}（object.find で一覧）", objectKey));
            }

            std::vector<const ScriptComponent*> scripts;
            std::string names;
            for (const auto& component : object->GetAllComponents()) {
                const auto* const script = dynamic_cast<const ScriptComponent*>(component.get());
                if (!script) {
                    continue;
                }
                names += names.empty() ? "" : "・";
                names += script->GetTypeName();
                if (componentName.empty() || componentName == script->GetTypeName()) {
                    scripts.push_back(script);
                }
            }
            if (scripts.empty()) {
                return RemoteReply::Fail(componentName.empty()
                    ? std::format("{} にスクリプトのコンポーネントがありません", object->GetName())
                    : std::format("{} に {} がありません（付いているのは {}）", object->GetName(), componentName,
                                  names.empty() ? "なし" : names));
            }
            if (scripts.size() > 1) {
                return RemoteReply::Fail(std::format("{} にスクリプトのコンポーネントが 2 つ以上あります。component で選んでください: {}",
                    object->GetName(), names));
            }
            target = scripts.front()->GetScriptObject();
            if (!target) {
                return RemoteReply::Fail(std::format("{} の {} はスクリプトのオブジェクトを持っていません（クラスが無くなったなど）",
                    object->GetName(), scripts.front()->GetTypeName()));
            }
            const asITypeInfo* const type = target->GetObjectType();
            for (asUINT i = 0; type && i < type->GetMethodCount(); ++i) {
                asIScriptFunction* const method = type->GetMethodByIndex(i, true);
                if (method && MatchesName(*method, functionName)) {
                    candidates.push_back(method);
                }
            }
            body["object"] = object->GetName();
            body["component"] = scripts.front()->GetTypeName();
        }

        std::string error;
        asIScriptFunction* const function = PickOverload(candidates, argumentList.size(), functionName, error);
        if (!function) {
            return RemoteReply::Fail(error);
        }
        const std::string declaration = Declaration(*function);

        const int stringTypeId = host->GetStringTypeId();
        std::vector<PreparedArgument> prepared(function->GetParamCount());
        for (asUINT i = 0; i < function->GetParamCount(); ++i) {
            int typeId = 0;
            asDWORD flags = 0;
            function->GetParam(i, &typeId, &flags);
            const ValueKind kind = KindOf(engine, typeId, stringTypeId);
            if (!IsSupportedParameter(kind, flags)) {
                return RemoteReply::Fail(std::format("{} の引数 {} の型は渡せません（使えるのは bool・整数・float・double・string・列挙）",
                    declaration, i + 1));
            }
            if (!PrepareArgument(engine, i, typeId, kind, argumentList[i], prepared[i], error)) {
                return RemoteReply::Fail(std::format("{}: {}", declaration, error));
            }
        }
        asDWORD returnFlags = 0;
        const int returnTypeId = function->GetReturnTypeId(&returnFlags);
        const ValueKind returnKind = KindOf(engine, returnTypeId, stringTypeId);
        if (!IsSupportedReturn(returnTypeId, returnKind, returnFlags)) {
            return RemoteReply::Fail(std::format("{} の戻り値の型は返せません（使えるのは void・bool・整数・float・double・string・列挙）",
                declaration));
        }

        json value = nullptr;
        std::string failure;
        const bool finished = host->Invoke(function, target,
            [&prepared](asIScriptContext* scriptContext) {
                for (asUINT i = 0; i < prepared.size(); ++i) {
                    const int result = PushArgument(*scriptContext, i, prepared[i]);
                    if (result < 0) {
                        return result;
                    }
                }
                return 0;
            },
            [&](asIScriptContext* scriptContext) { value = ReadReturn(*scriptContext, returnTypeId, returnKind, returnFlags); },
            [&declaration]() { return std::format("script.call の {}", declaration); },
            &failure);
        if (!finished) {
            return RemoteReply::Fail(failure);
        }

        body["function"] = declaration;
        body["value"] = std::move(value);
        return RemoteReply::Ok(std::move(body));
    }
}
