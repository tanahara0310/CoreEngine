#include "pch.h"
#include "Script/Binding/TestBinding.h"

#include "Script/Binding/BindingRegistrar.h"
#include "Utility/Logger/Logger.h"

#include <string>

namespace CoreEngine::Script
{
    namespace
    {
        constexpr SubCategory kTestCategory{ "Test" };

        void Pass(const std::string& message)
        {
            Logger::GetInstance().Logf(LogLevel::Info, LogCategory::Script, kTestCategory, "PASS: {}", message);
        }

        void Fail(const std::string& message)
        {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Script, kTestCategory, "FAIL: {}", message);
        }

        bool Check(bool condition, const std::string& message)
        {
            if (condition) {
                Pass(message);
            } else {
                Fail(message);
            }
            return condition;
        }

        void Done()
        {
            Logger::GetInstance().Logf(LogLevel::Info, LogCategory::Script, kTestCategory, "DONE");
        }
    }

    bool RegisterTestBinding(asIScriptEngine* engine)
    {
        if (!engine) {
            return false;
        }
        BindingRegistrar registrar(engine);
        registrar.Namespace("Test");
        registrar.Function("bool Check(bool condition, const string &in message)", asFUNCTION(Check));
        registrar.Function("void Pass(const string &in message)", asFUNCTION(Pass));
        registrar.Function("void Fail(const string &in message)", asFUNCTION(Fail));
        registrar.Function("void Done()", asFUNCTION(Done));
        registrar.Namespace("");
        return registrar.Succeeded();
    }
}
