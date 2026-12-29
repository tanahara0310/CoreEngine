#include "pch.h"
#include "ShaderCompiler.h"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "Graphics/Shader/Cook/CookedShader.h"
#include "Utility/Logger/Logger.h"
#include "Graphics/Asset/AssetDatabase.h"
#include "EngineSystem/Startup/StartupProgress.h"
#include "Cache/ShaderCacheKey.h"
#include "Cache/ShaderCacheStore.h"
#include "Cache/ShaderBlobCache.h"
#include "Cache/ShaderManifest.h"
#include "Utility/Path/ProjectPaths.h"


#pragma comment(lib, "dxcompiler.lib")


namespace CoreEngine
{
    namespace
    {
        /// Externals に置いた外部のシェーダを include で探すフォルダ（エンジンの根から）
        constexpr const wchar_t* kExternalIncludeFolders[] = {
            L"Externals/FidelityFX-FSR3/upscalers/fsr3/include/gpu",
        };
    }

    void ShaderCompiler::Initialize()
    {

        //========================================================
        // DXCの初期化
        //========================================================

        // dxcCompilerを初期化
        HRESULT hr = DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&dxcUtils));
        assert(SUCCEEDED(hr));
        hr = DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&dxcCompiler));
        assert(SUCCEEDED(hr));

        // 現時点でincludeしない為、includeに対応する為の設定を行う
        hr = dxcUtils->CreateDefaultIncludeHandler(&includeHandler);
        assert(SUCCEEDED(hr));

        // 既定ハンドラを包んで「実際に開いたファイル」を記録できるようにする。
        // この記録がキャッシュの依存マニフェスト（.deps）になる
        recordingIncludeHandler_.SetInner(includeHandler.Get());

        compilerVersion_ = QueryCompilerVersion();
    }

    std::string ShaderCompiler::QueryCompilerVersion() const
    {
        std::string version;

        Microsoft::WRL::ComPtr<IDxcVersionInfo> versionInfo;
        if (SUCCEEDED(dxcCompiler.As(&versionInfo)) && versionInfo) {
            UINT32 major = 0;
            UINT32 minor = 0;
            if (SUCCEEDED(versionInfo->GetVersion(&major, &minor))) {
                version = std::to_string(major) + "." + std::to_string(minor);
            }

            Microsoft::WRL::ComPtr<IDxcVersionInfo2> versionInfo2;
            if (SUCCEEDED(versionInfo.As(&versionInfo2)) && versionInfo2) {
                UINT32 commitCount = 0;
                char* commitHash = nullptr;
                if (SUCCEEDED(versionInfo2->GetCommitInfo(&commitCount, &commitHash)) && commitHash) {
                    version += "-";
                    version += commitHash;
                    CoTaskMemFree(commitHash);
                }
            }
        }

        if (version.empty()) {
            // バージョン情報を取れないビルドでも DLL の差し替えは検出したいので、
            // dxcompiler.dll のサイズと更新時刻で代用する
            HMODULE module = GetModuleHandleW(L"dxcompiler.dll");
            wchar_t modulePath[MAX_PATH] = {};
            if (module && GetModuleFileNameW(module, modulePath, MAX_PATH)) {
                std::error_code errorCode;
                const std::filesystem::path path(modulePath);
                const auto fileSize = std::filesystem::file_size(path, errorCode);
                if (!errorCode) {
                    const auto writeTime = std::filesystem::last_write_time(path, errorCode);
                    if (!errorCode) {
                        version = "dll:" + std::to_string(fileSize) + ":" +
                            std::to_string(writeTime.time_since_epoch().count());
                    }
                }
            }
        }

        return version.empty() ? std::string("unknown") : version;
    }

    std::wstring ShaderCompiler::ResolveShaderPath(const std::wstring& filePath) const
    {
        // AssetDatabaseでパス解決を試みる
        std::wstring resolvedPath = filePath;
        std::filesystem::path fsPath(filePath);
        if (fsPath.is_relative()) {
            // カレント基準の absolute() だと、起動方法で読み先が変わる
            fsPath = ProjectPaths::Resolve(Logger::GetInstance().PathToUtf8(fsPath));
        }
        if (!std::filesystem::exists(fsPath)) {
            // 検索キーは UTF-8 のテキストとして渡す（AssetDatabase の登録名も UTF-8）
            std::string fileName = Logger::GetInstance().PathToUtf8(std::filesystem::path(filePath).filename());
            std::filesystem::path assetPath = AssetDatabase::GetInstance().FindAssetPath(fileName);
            if (!assetPath.empty()) {
                resolvedPath = assetPath.wstring();
            }
        } else {
            resolvedPath = fsPath.wstring();
        }
        return resolvedPath;
    }

    std::vector<std::wstring> ShaderCompiler::BuildIncludeArgs() const
    {
        std::vector<std::wstring> includeArgs;
        for (const auto& dir : AssetDatabase::GetInstance().GetShaderIncludeDirectories())
        {
            includeArgs.push_back(L"-I");
            includeArgs.push_back(dir.wstring());
        }
        for (const wchar_t* folder : kExternalIncludeFolders)
        {
            includeArgs.push_back(L"-I");
            includeArgs.push_back((ProjectPaths::EngineRoot() / folder).wstring());
        }
        return includeArgs;
    }

    Microsoft::WRL::ComPtr<IDxcBlob> ShaderCompiler::CreateBlobFromBytes(const std::vector<uint8_t>& bytes) const
    {
        if (bytes.empty() || !dxcUtils) {
            return nullptr;
        }

        Microsoft::WRL::ComPtr<IDxcBlobEncoding> blob;
        const HRESULT hr = dxcUtils->CreateBlob(
            bytes.data(), static_cast<UINT32>(bytes.size()), DXC_CP_ACP, &blob);
        if (FAILED(hr) || !blob) {
            return nullptr;
        }

        // IDxcBlobEncoding は IDxcBlob を継承しているので、そのまま返せる
        return blob;
    }

    std::vector<std::wstring> ShaderCompiler::BuildArgumentStrings(
        const std::wstring& resolvedPath,
        const std::wstring& profile,
        const std::wstring& entryPoint,
        const std::vector<std::wstring>& includeArgs)
    {
        // キャッシュキーの材料にするため、まず所有権のある wstring で作る
        //（ポインタだけ持つとキーが取れない）
        std::vector<std::wstring> argumentStrings;
        argumentStrings.push_back(resolvedPath);   // コンパイル対象のhlslファイル
        if (!entryPoint.empty()) {
            argumentStrings.push_back(L"-E");
            argumentStrings.push_back(entryPoint); // エントリーポイント
        }
        argumentStrings.push_back(L"-T");
        argumentStrings.push_back(profile);        // ShaderProfileの設定
        argumentStrings.push_back(L"-Zi");         // デバッグ情報を埋め込む
        argumentStrings.push_back(L"-Od");         // 最適化を外す
        argumentStrings.push_back(L"-Zpr");        // メモリレイアウトは行優先

        for (const std::wstring& includeArg : includeArgs) {
            argumentStrings.push_back(includeArg);
        }

        return argumentStrings;
    }

    PreparedShaderCompile ShaderCompiler::Prepare(
        const std::wstring& filePath,
        const wchar_t* profile,
        const wchar_t* entryPoint) const
    {
        PreparedShaderCompile prepared;
        prepared.resolvedPath = ResolveShaderPath(filePath);
        prepared.profile = profile ? profile : L"";
        prepared.entryPoint = entryPoint ? entryPoint : L"";
        prepared.argumentStrings = BuildArgumentStrings(
            prepared.resolvedPath, prepared.profile, prepared.entryPoint, BuildIncludeArgs());
        return prepared;
    }

    Microsoft::WRL::ComPtr<IDxcBlob> ShaderCompiler::CompileShader(const std::wstring& filePath, const wchar_t* profile)
    {
        return CompileInternal(filePath, profile, L"main");
    }

    Microsoft::WRL::ComPtr<IDxcBlob> ShaderCompiler::CompileShader(const std::wstring& filePath,
        const wchar_t* profile, const wchar_t* entryPoint, std::string* errorMessage)
    {
        return CompileInternal(filePath, profile, entryPoint, errorMessage);
    }

    Microsoft::WRL::ComPtr<IDxcBlob> ShaderCompiler::CompileShaderLibrary(const std::wstring& filePath)
    {
        // DXRライブラリはlib_6_6でコンパイル（-Eによるエントリーポイント指定なし）
        return CompileInternal(filePath, L"lib_6_6", nullptr);
    }

    Microsoft::WRL::ComPtr<IDxcBlob> ShaderCompiler::LoadCookedShader(const PreparedShaderCompile& prepared) const
    {
        const std::filesystem::path cookedPath =
            CookedShader::Find(prepared.resolvedPath, prepared.profile, prepared.entryPoint);
        if (cookedPath.empty()) {
            return nullptr;
        }

        std::ifstream file(cookedPath, std::ios::binary);
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        Microsoft::WRL::ComPtr<IDxcBlob> blob = CreateBlobFromBytes(bytes);
        if (!blob) {
            Logger::GetInstance().Logf(LogLevel::WARNING, LogCategory::Shader,
                "クック済みのシェーダを読めないので、コンパイルし直します: {}",
                Logger::GetInstance().PathToUtf8(cookedPath));
            return nullptr;
        }

        ShaderBlobCache::GetInstance().Store(
            prepared.resolvedPath, prepared.profile, prepared.entryPoint, bytes.data(), bytes.size());
        Logger::GetInstance().Log(
            std::format(L"Compile Cooked, path:{}, profile:{}", prepared.resolvedPath, prepared.profile),
            LogLevel::INFO,
            LogCategory::Shader);
        return blob;
    }

    Microsoft::WRL::ComPtr<IDxcBlob> ShaderCompiler::CompileForCooking(
        const std::wstring& filePath,
        const std::wstring& profile,
        const std::wstring& entryPoint,
        std::string& errorMessage,
        std::string* warningMessage)
    {
        Logger& log = Logger::GetInstance();
        if (warningMessage) {
            warningMessage->clear();
        }
        const PreparedShaderCompile prepared =
            Prepare(filePath, profile.c_str(), entryPoint.empty() ? nullptr : entryPoint.c_str());
        std::error_code errorCode;
        if (!prepared.IsValid() || !std::filesystem::is_regular_file(prepared.resolvedPath, errorCode)) {
            errorMessage = log.WideToUtf8(filePath) + " が見つかりません";
            return nullptr;
        }

        Microsoft::WRL::ComPtr<IDxcBlobEncoding> shaderSource;
        if (FAILED(dxcUtils->LoadFile(prepared.resolvedPath.c_str(), nullptr, &shaderSource)) || !shaderSource) {
            errorMessage = log.WideToUtf8(prepared.resolvedPath) + " を読めませんでした";
            return nullptr;
        }
        DxcBuffer sourceBuffer{};
        sourceBuffer.Ptr = shaderSource->GetBufferPointer();
        sourceBuffer.Size = shaderSource->GetBufferSize();
        sourceBuffer.Encoding = DXC_CP_UTF8;

        // 通常と同じ引数に、デバッグ情報を出力から外す指定を足す
        std::vector<std::wstring> argumentStrings = prepared.argumentStrings;
        argumentStrings.push_back(L"-Qstrip_debug");
        std::vector<LPCWSTR> arguments;
        arguments.reserve(argumentStrings.size());
        for (const std::wstring& argument : argumentStrings) {
            arguments.push_back(argument.c_str());
        }

        Microsoft::WRL::ComPtr<IDxcResult> result;
        const HRESULT hr = dxcCompiler->Compile(&sourceBuffer, arguments.data(),
            static_cast<UINT32>(arguments.size()), includeHandler.Get(), IID_PPV_ARGS(&result));
        HRESULT status = E_FAIL;
        if (SUCCEEDED(hr) && result) {
            result->GetStatus(&status);
        }
        if (FAILED(status)) {
            Microsoft::WRL::ComPtr<IDxcBlobUtf8> errors;
            if (result) {
                result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);
            }
            errorMessage = log.WideToUtf8(prepared.resolvedPath) + " をコンパイルできませんでした";
            if (errors && errors->GetStringLength() > 0) {
                errorMessage += ": ";
                errorMessage += errors->GetStringPointer();
            }
            return nullptr;
        }

        Microsoft::WRL::ComPtr<IDxcBlob> object;
        result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr);
        if (!object || object->GetBufferSize() == 0) {
            errorMessage = log.WideToUtf8(prepared.resolvedPath) + " のコンパイル結果を取り出せませんでした";
            return nullptr;
        }
        if (warningMessage) {
            Microsoft::WRL::ComPtr<IDxcBlobUtf8> warnings;
            result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&warnings), nullptr);
            if (warnings && warnings->GetStringLength() > 0) {
                *warningMessage = warnings->GetStringPointer();
            }
        }
        return object;
    }

    Microsoft::WRL::ComPtr<IDxcBlob> ShaderCompiler::CompileInternal(
        const std::wstring& filePath,
        const wchar_t* profile,
        const wchar_t* entryPoint,
        std::string* errorMessage)
    {
        PreparedShaderCompile prepared = Prepare(filePath, profile, entryPoint);

        Microsoft::WRL::ComPtr<IDxcBlob> blob = CompilePrepared(prepared, errorMessage);

        // 次回のコールド起動で並列に事前コンパイルできるよう、コンパイルできた要求を記録しておく。
        // 事前コンパイル側（ShaderPrewarm）は CompileToCache を直接呼ぶので、
        // ここに記録が二重に入ることはない
        if (blob) {
            ShaderManifest::GetInstance().Record(prepared.resolvedPath, profile, entryPoint);
        }
        return blob;
    }

    Microsoft::WRL::ComPtr<IDxcBlob> ShaderCompiler::CompilePrepared(const PreparedShaderCompile& prepared,
        std::string* errorMessage)
    {
        return CompileOrLoad(prepared, errorMessage, WarningPolicy::Accept);
    }

    bool ShaderCompiler::CompileToCache(const PreparedShaderCompile& prepared)
    {
        std::string error;
        return CompileOrLoad(prepared, &error, WarningPolicy::Reject) != nullptr;
    }

    Microsoft::WRL::ComPtr<IDxcBlob> ShaderCompiler::CompileOrLoad(const PreparedShaderCompile& prepared,
        std::string* errorMessage, WarningPolicy warningPolicy)
    {
        if (!prepared.IsValid()) {
            if (errorMessage) {
                *errorMessage = Logger::GetInstance().WideToUtf8(prepared.resolvedPath) + " が見つかりません";
            }
            return nullptr;
        }

        const std::wstring& resolvedPath = prepared.resolvedPath;
        const std::wstring& profile = prepared.profile;

        // ===== メモリキャッシュ照会 =====
        // 事前コンパイルが同じ要求を既に処理していれば、ファイル I/O もハッシュ計算も
        // 一切せずに返せる。これが無いと事前コンパイルは
        // 「同じ検証コストを 2 回払う」だけの遅延要因になる
        {
            std::vector<uint8_t> memoryBytes;
            if (ShaderBlobCache::GetInstance().TryGet(
                resolvedPath, profile, prepared.entryPoint, memoryBytes)) {
                if (Microsoft::WRL::ComPtr<IDxcBlob> blob = CreateBlobFromBytes(memoryBytes)) {
                    return blob;
                }
            }
        }

        // 書き出したゲームでは、書き出し時にコンパイルした DXIL を使う
        if (Microsoft::WRL::ComPtr<IDxcBlob> cookedBlob = LoadCookedShader(prepared)) {
            return cookedBlob;
        }

        // これからシェーダーを用意する旨をログ出力
        Logger::GetInstance().Log(
            std::format(L"Begin CompileShader, path:{}, profile:{}", resolvedPath, profile),
            LogLevel::INFO,
            LogCategory::Shader);

        // 起動中はコンパイルするシェーダの名前をローディング画面へ送る。
        // ワーカースレッドからの Tick は StartupProgress 側で捨てられる
        if (StartupProgress::IsActive()) {
            StartupProgress::Tick(
                ("シェーダ " + Logger::GetInstance().PathToUtf8(std::filesystem::path(resolvedPath).filename())).c_str());
        }

        // hlslファイルを読み込む
        Microsoft::WRL::ComPtr<IDxcBlobEncoding> shaderSource;
        HRESULT hr = dxcUtils->LoadFile(resolvedPath.c_str(), nullptr, &shaderSource);

        // 読めなかったら nullptr を返す。Development 構成は assert が無効なので、
        // ここで抜けないと直後の GetBufferPointer() が null 参照で落ちる。
        // 事前コンパイルは古くなった一覧を読むことがあるので、この経路は実際に通る。
        if (FAILED(hr) || !shaderSource) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Shader,
                "シェーダファイルを読み込めませんでした: {} (hr=0x{:08X})",
                Logger::GetInstance().PathToUtf8(resolvedPath), static_cast<uint32_t>(hr));
            if (errorMessage) {
                *errorMessage = Logger::GetInstance().PathToUtf8(resolvedPath) + " を読めませんでした";
                return nullptr;
            }
            assert(false && "シェーダファイルが読み込めない");
            return nullptr;
        }

        // 読み込んだファイルの内容を設定する
        DxcBuffer shaderSourceBuffer;
        shaderSourceBuffer.Ptr = shaderSource->GetBufferPointer();
        shaderSourceBuffer.Size = shaderSource->GetBufferSize();
        // UTF-8の文字コード
        shaderSourceBuffer.Encoding = DXC_CP_UTF8;

        const std::vector<std::wstring>& argumentStrings = prepared.argumentStrings;

        std::vector<LPCWSTR> arguments;
        arguments.reserve(argumentStrings.size());
        for (const std::wstring& argument : argumentStrings) {
            arguments.push_back(argument.c_str());
        }

        // ===== キャッシュ照会 =====
        // 一次キーは「本体のバイト列 + 引数一式 + DXCバージョン」。
        // include の中身は .deps 側で二段階に検証される（ShaderCacheStore 参照）
        ShaderCacheStore& cacheStore = ShaderCacheStore::GetInstance();
        ShaderCacheStore::EntryInfo cacheEntry;
        if (cacheStore.IsEnabled()) {
            cacheEntry.primaryKey = ShaderCacheKey::ComputePrimaryKey(
                shaderSourceBuffer.Ptr, shaderSourceBuffer.Size, argumentStrings, compilerVersion_);
            cacheEntry.sourcePathUtf8 = Logger::GetInstance().PathToUtf8(resolvedPath);
            cacheEntry.profile = Logger::GetInstance().WideToUtf8(profile);

            std::vector<uint8_t> cachedBytes;
            if (cacheStore.TryLoad(cacheEntry, cachedBytes)) {
                if (Microsoft::WRL::ComPtr<IDxcBlob> cachedBlob = CreateBlobFromBytes(cachedBytes)) {
                    // 同じ要求が同一プロセス内で再度来たときに、ここまでの
                    // 読み込み + SHA-256 + .deps 照合を省けるようメモリへ載せる
                    ShaderBlobCache::GetInstance().Store(
                        resolvedPath, profile, prepared.entryPoint,
                        cachedBytes.data(), cachedBytes.size());

                    Logger::GetInstance().Log(
                        std::format(L"Compile Cached, path:{}, profile:{}", resolvedPath, profile),
                        LogLevel::INFO,
                        LogCategory::Shader);
                    return cachedBlob;
                }
                // 包めなかった場合はキャッシュを無かったことにして通常コンパイルへ落ちる
            }
        }

        // ===== 実際にshaderをcompileする =====
        // 依存追跡のため、既定ハンドラではなく記録付きハンドラを渡す
        recordingIncludeHandler_.Reset();

        Microsoft::WRL::ComPtr<IDxcResult> shaderResult;
        hr = dxcCompiler->Compile(&shaderSourceBuffer, // 読み込んだファイル
            arguments.data(),                      // コンパイルオプション
            static_cast<UINT32>(arguments.size()), // コンパイルオプションの数
            &recordingIncludeHandler_,             // includeの設定（開いたファイルを記録する）
            IID_PPV_ARGS(&shaderResult)            // 結果
        );

        // コンパイルが上手く行かなかったら落とす
        assert(SUCCEEDED(hr));

        // 警告・エラーが出たらログ出力
        Microsoft::WRL::ComPtr<IDxcBlobUtf8> shaderError;
        shaderResult->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&shaderError), nullptr);
        if (shaderError != nullptr && shaderError->GetStringLength() != 0) {
            const std::string message(shaderError->GetStringPointer());
            if (errorMessage) {
                HRESULT status = E_FAIL;
                shaderResult->GetStatus(&status);
                if (FAILED(status)) {
                    Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Shader, "{}", message);
                    *errorMessage = Logger::GetInstance().PathToUtf8(resolvedPath) + " をコンパイルできませんでした: " + message;
                    return nullptr;
                }
                Logger::GetInstance().Logf(LogLevel::WARNING, LogCategory::Shader, "{}", message);
                if (warningPolicy == WarningPolicy::Reject) {
                    *errorMessage = Logger::GetInstance().PathToUtf8(resolvedPath) + " に警告があります: " + message;
                    return nullptr;
                }
            } else {
                Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Shader, "{}", message);
                assert(false);
            }
        }

        // コンパイル結果から実行用のバイナリを取得
        Microsoft::WRL::ComPtr<IDxcBlob> shaderBlob;
        hr = shaderResult->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&shaderBlob), nullptr);
        // バイナリが取得できなかったら落とす
        assert(SUCCEEDED(hr));

        // ===== キャッシュへ保存 =====
        // 実際に開いた include を依存として記録する。自前の #include スキャンでは
        // 条件付きインクルードや検索パス解決を取りこぼす
        if (cacheStore.IsEnabled() && shaderBlob) {
            Sha256Hasher sourceHasher;
            sourceHasher.Update(shaderSourceBuffer.Ptr, shaderSourceBuffer.Size);
            cacheEntry.sourceHash = sourceHasher.Finish();
            cacheStore.Save(
                cacheEntry,
                shaderBlob->GetBufferPointer(),
                shaderBlob->GetBufferSize(),
                recordingIncludeHandler_.GetOpenedFiles());
        }

        // 事前コンパイルの結果を本来の PSO 生成コードへ渡す経路。
        // ディスクキャッシュ経由でも動くが、それだと検証コストを二度払う
        if (shaderBlob) {
            ShaderBlobCache::GetInstance().Store(
                resolvedPath, profile, prepared.entryPoint,
                shaderBlob->GetBufferPointer(), shaderBlob->GetBufferSize());
        }

        // コンパイル成功ログ
        Logger::GetInstance().Log(
            std::format(L"Compile Succeeded, path:{}, profile:{}", resolvedPath, profile),
            LogLevel::INFO,
            LogCategory::Shader);

        // 生成したバイナリを返す
        return shaderBlob;
    }
}
