#include "pch.h"
#include "ShaderProgram.h"
#include "Utility/Logger/Logger.h"

#include <cassert>

namespace CoreEngine
{
    void ShaderProgramCache::Initialize()
    {
        if (initialized_) {
            return;
        }
        compiler_.Initialize();
        // ここが要点: リフレクションビルダーが持つ IDxcUtils の生ポインタは、
        // 同じオブジェクトが所有する compiler_ のものなので寿命が必ず一致する。
        reflectionBuilder_.Initialize(compiler_.GetDxcUtils());
        initialized_ = true;
    }

    const ShaderProgram* ShaderProgramCache::GetOrCreateLibrary(
        const std::wstring& libPath, const std::string& debugName)
    {
        assert(initialized_ && "ShaderProgramCache::Initialize() を先に呼ぶこと");

        const std::wstring key = MakeKey(libPath, L"lib");
        if (auto it = programs_.find(key); it != programs_.end()) {
            ++hitCount_;
            return it->second.get();
        }

        // ライブラリはエントリーポイント指定なし（-E を付けない）
        Microsoft::WRL::ComPtr<IDxcBlob> lib = compiler_.CompileShaderLibrary(libPath);
        if (!lib) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Shader,
                "シェーダーライブラリのコンパイルに失敗しました: name={}", debugName);
            return nullptr;
        }

        auto program = std::make_unique<ShaderProgram>();
        program->cs_ = lib.Get();   // DXR の State Object へ渡す blob はここから取る
        program->debugName_ = debugName;
        program->reflection_ = reflectionBuilder_.BuildFromLibrary(lib.Get(), debugName);
        blobs_.emplace(key, std::move(lib));

        const ShaderProgram* result = program.get();
        programs_.emplace(key, std::move(program));
        return result;
    }

    void ShaderProgramCache::LogSummary() const
    {
        Logger::GetInstance().Logf(LogLevel::INFO, LogCategory::Shader,
            "ShaderProgramCache: プログラム {} 本（ヒット {} 回） / blob {} 本（ヒット {} 回）"
            "。blob のヒット分だけ DXC 呼び出しを省けている",
            programs_.size(), hitCount_, blobs_.size(), blobHitCount_);
    }

    IDxcBlob* ShaderProgramCache::GetOrCompile(
        const std::wstring& path, const wchar_t* profile, std::string* errorMessage)
    {
        const std::wstring key = MakeKey(path, profile);
        if (auto it = blobs_.find(key); it != blobs_.end()) {
            ++blobHitCount_;
            return it->second.Get();
        }
        Microsoft::WRL::ComPtr<IDxcBlob> blob = compiler_.CompileShader(path, profile, L"main", errorMessage);
        if (!blob) {
            return nullptr;
        }
        return blobs_.emplace(key, std::move(blob)).first->second.Get();
    }

    std::wstring ShaderProgramCache::MakeKey(const std::wstring& a, const std::wstring& b)
    {
        // パスに現れない区切りを使う
        return a + L"\n" + b;
    }

    const ShaderProgram* ShaderProgramCache::GetOrCreateGraphics(
        const std::wstring& vsPath, const std::wstring& psPath, const std::string& debugName,
        const wchar_t* vsProfile, const wchar_t* psProfile)
    {
        assert(initialized_ && "ShaderProgramCache::Initialize() を先に呼ぶこと");

        const std::wstring key = MakeKey(MakeKey(vsPath, psPath), MakeKey(vsProfile, psProfile));
        if (auto it = programs_.find(key); it != programs_.end()) {
            ++hitCount_;
            return it->second.get();
        }

        IDxcBlob* vs = GetOrCompile(vsPath, vsProfile);
        IDxcBlob* ps = GetOrCompile(psPath, psProfile);
        if (!vs || !ps) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Shader,
                "シェーダーのコンパイルに失敗しました: name={} (vs={}, ps={})",
                debugName, static_cast<const void*>(vs), static_cast<const void*>(ps));
            return nullptr;
        }

        auto program = std::make_unique<ShaderProgram>();
        program->vs_ = vs;
        program->ps_ = ps;
        program->debugName_ = debugName;
        program->reflection_ = reflectionBuilder_.BuildFromShaders(vs, ps, debugName);

        const ShaderProgram* result = program.get();
        programs_.emplace(key, std::move(program));
        return result;
    }

    const ShaderProgram* ShaderProgramCache::GetOrCreateMesh(
        const std::wstring& asPath, const std::wstring& msPath, const std::wstring& psPath,
        const std::string& debugName,
        const wchar_t* asProfile, const wchar_t* msProfile, const wchar_t* psProfile)
    {
        assert(initialized_ && "ShaderProgramCache::Initialize() を先に呼ぶこと");

        const std::wstring key = MakeKey(MakeKey(MakeKey(asPath, msPath), psPath),
            MakeKey(MakeKey(asProfile, msProfile), psProfile));
        if (auto it = programs_.find(key); it != programs_.end()) {
            ++hitCount_;
            return it->second.get();
        }

        IDxcBlob* as = asPath.empty() ? nullptr : GetOrCompile(asPath, asProfile);
        IDxcBlob* ms = GetOrCompile(msPath, msProfile);
        IDxcBlob* ps = GetOrCompile(psPath, psProfile);
        if ((!asPath.empty() && !as) || !ms || !ps) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Shader,
                "メッシュシェーダのコンパイルに失敗しました: name={} (as={}, ms={}, ps={})",
                debugName, static_cast<const void*>(as), static_cast<const void*>(ms), static_cast<const void*>(ps));
            return nullptr;
        }

        auto program = std::make_unique<ShaderProgram>();
        program->as_ = as;
        program->ms_ = ms;
        program->ps_ = ps;
        program->debugName_ = debugName;
        program->reflection_ = reflectionBuilder_.BuildFromMeshShaders(as, ms, ps, debugName);

        const ShaderProgram* result = program.get();
        programs_.emplace(key, std::move(program));
        return result;
    }

    const ShaderProgram* ShaderProgramCache::GetOrCreateCompute(
        const std::wstring& csPath, const std::string& debugName,
        const wchar_t* profile, std::string* errorMessage)
    {
        assert(initialized_ && "ShaderProgramCache::Initialize() を先に呼ぶこと");

        // プロファイルまでキーに含める。同じ .hlsl を cs_6_0 と cs_6_6 で使い分ける
        // 呼び出しが実在する（RT シャドウのデノイザ 3 本）ため、
        // パスだけをキーにすると片方のプログラムがもう片方に化ける。
        const std::wstring key = MakeKey(csPath, profile);
        if (auto it = programs_.find(key); it != programs_.end()) {
            ++hitCount_;
            return it->second.get();
        }

        IDxcBlob* cs = GetOrCompile(csPath, profile, errorMessage);
        if (!cs) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Shader,
                "コンピュートシェーダーのコンパイルに失敗しました: name={}", debugName);
            return nullptr;
        }

        auto program = std::make_unique<ShaderProgram>();
        program->cs_ = cs;
        program->debugName_ = debugName;
        program->reflection_ = reflectionBuilder_.BuildFromComputeShader(cs, debugName);

        const ShaderProgram* result = program.get();
        programs_.emplace(key, std::move(program));
        return result;
    }
}
