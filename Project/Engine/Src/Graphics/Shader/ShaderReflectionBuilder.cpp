#include "pch.h"
#include "ShaderReflectionBuilder.h"
#include "Graphics/Shader/CBufferReflectionCheck.h"
#include "Utility/Logger/Logger.h"
#include <cassert>
#include <map>

namespace CoreEngine
{
    void ShaderReflectionBuilder::Initialize(IDxcUtils* dxcUtils) {
        assert(dxcUtils != nullptr);
        dxcUtils_ = dxcUtils;
    }

    std::unique_ptr<ShaderReflectionData> ShaderReflectionBuilder::BuildFromShaders(
        IDxcBlob* vertexShaderBlob,
        IDxcBlob* pixelShaderBlob,
        const std::string& shaderName) {

        auto reflectionData = std::make_unique<ShaderReflectionData>();
        reflectionData->SetShaderName(shaderName);

        // 頂点シェーダーをリフレクション
        if (vertexShaderBlob) {
            ReflectShader(vertexShaderBlob, D3D12_SHADER_VISIBILITY_VERTEX, *reflectionData);
        }

        // ピクセルシェーダーをリフレクション
        if (pixelShaderBlob) {
            ShaderReflectionData psData;
            ReflectShader(pixelShaderBlob, D3D12_SHADER_VISIBILITY_PIXEL, psData);
            reflectionData->Merge(psData);
        }

        // デバッグ出力
#ifdef _DEBUG
        Logger::GetInstance().Logf(LogLevel::INFO, LogCategory::Shader, "{}", reflectionData->ToString());
#endif

        return reflectionData;
    }

    std::unique_ptr<ShaderReflectionData> ShaderReflectionBuilder::BuildFromMeshShaders(
        IDxcBlob* amplificationShaderBlob,
        IDxcBlob* meshShaderBlob,
        IDxcBlob* pixelShaderBlob,
        const std::string& shaderName) {

        auto reflectionData = std::make_unique<ShaderReflectionData>();
        reflectionData->SetShaderName(shaderName);

        // 段ごとに見て合わせる（同じ資源を複数の段が使えば可視性は ALL になる）
        const std::pair<IDxcBlob*, D3D12_SHADER_VISIBILITY> stages[] = {
            { amplificationShaderBlob, D3D12_SHADER_VISIBILITY_AMPLIFICATION },
            { meshShaderBlob, D3D12_SHADER_VISIBILITY_MESH },
            { pixelShaderBlob, D3D12_SHADER_VISIBILITY_PIXEL },
        };
        for (const auto& [blob, visibility] : stages) {
            if (!blob) {
                continue;
            }
            ShaderReflectionData stageData;
            ReflectShader(blob, visibility, stageData);
            reflectionData->Merge(stageData);
        }

#ifdef _DEBUG
        Logger::GetInstance().Logf(LogLevel::INFO, LogCategory::Shader, "{}", reflectionData->ToString());
#endif

        return reflectionData;
    }

    std::unique_ptr<ShaderReflectionData> ShaderReflectionBuilder::BuildFromShader(
        IDxcBlob* shaderBlob,
        D3D12_SHADER_VISIBILITY visibility,
        const std::string& shaderName) {

        auto reflectionData = std::make_unique<ShaderReflectionData>();
        reflectionData->SetShaderName(shaderName);

        if (shaderBlob) {
            ReflectShader(shaderBlob, visibility, *reflectionData);
        }

#ifdef _DEBUG
        Logger::GetInstance().Logf(LogLevel::INFO, LogCategory::Shader, "{}", reflectionData->ToString());
#endif

        return reflectionData;
    }

    std::unique_ptr<ShaderReflectionData> ShaderReflectionBuilder::BuildFromComputeShader(
        IDxcBlob* computeShaderBlob,
        const std::string& shaderName) {

        return BuildFromShader(computeShaderBlob, D3D12_SHADER_VISIBILITY_ALL, shaderName);
    }

    std::unique_ptr<ShaderReflectionData> ShaderReflectionBuilder::BuildFromLibrary(
        IDxcBlob* libraryBlob,
        const std::string& shaderName) {

        auto reflectionData = std::make_unique<ShaderReflectionData>();
        reflectionData->SetShaderName(shaderName);

        if (libraryBlob) {
            ReflectLibrary(libraryBlob, *reflectionData);
        }

#ifdef _DEBUG
        Logger::GetInstance().Logf(LogLevel::INFO, LogCategory::Shader, "{}", reflectionData->ToString());
#endif

        return reflectionData;
    }

    void ShaderReflectionBuilder::ReflectLibrary(
        IDxcBlob* libraryBlob,
        ShaderReflectionData& outData) {

        assert(dxcUtils_ != nullptr);
        assert(libraryBlob != nullptr);

        DxcBuffer reflectionBuffer;
        reflectionBuffer.Ptr = libraryBlob->GetBufferPointer();
        reflectionBuffer.Size = libraryBlob->GetBufferSize();
        reflectionBuffer.Encoding = 0;

        // ライブラリは ID3D12ShaderReflection では読めない。専用のインターフェースを使う
        Microsoft::WRL::ComPtr<ID3D12LibraryReflection> libraryReflection;
        HRESULT hr = dxcUtils_->CreateReflection(
            &reflectionBuffer, IID_PPV_ARGS(libraryReflection.GetAddressOf()));
        if (FAILED(hr)) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Shader,
                "ライブラリのリフレクション生成に失敗しました: shader={} HRESULT={:#010x}",
                outData.GetShaderName(), static_cast<uint32_t>(hr));
            return;
        }

        D3D12_LIBRARY_DESC libraryDesc{};
        libraryReflection->GetDesc(&libraryDesc);

        // エクスポートされた関数（RayGeneration / Miss / ClosestHit ...）を全部見る。
        // 同じリソースが複数の関数から参照されるのが普通だが、AddOrMergeBinding が
        // 名前・レジスタ・スペースで重複をまとめるのでそのまま流し込んでよい。
        for (UINT fi = 0; fi < libraryDesc.FunctionCount; ++fi) {
            ID3D12FunctionReflection* function = libraryReflection->GetFunctionByIndex(static_cast<INT>(fi));
            if (!function) {
                continue;
            }

            D3D12_FUNCTION_DESC functionDesc{};
            if (FAILED(function->GetDesc(&functionDesc))) {
                continue;
            }

            // cbuffer 名 → バイトサイズ。RootConstants のサイズ推定に使う。
            // ついでに C++ 側のフィールド表との突き合わせもここで走らせる。
            std::map<std::string, UINT> cbufferSizes;
            for (UINT ci = 0; ci < functionDesc.ConstantBuffers; ++ci) {
                ID3D12ShaderReflectionConstantBuffer* cbuffer = function->GetConstantBufferByIndex(ci);
                if (!cbuffer) {
                    continue;
                }
                D3D12_SHADER_BUFFER_DESC bufferDesc{};
                if (FAILED(cbuffer->GetDesc(&bufferDesc)) || !bufferDesc.Name) {
                    continue;
                }
                cbufferSizes[bufferDesc.Name] = bufferDesc.Size;

#if CB_REFLECTION_CHECK_ENABLED
                Cb::CheckAgainstReflection(cbuffer, bufferDesc, outData.GetShaderName());
#endif
            }

            for (UINT ri = 0; ri < functionDesc.BoundResources; ++ri) {
                D3D12_SHADER_INPUT_BIND_DESC bindDesc{};
                if (FAILED(function->GetResourceBindingDesc(ri, &bindDesc)) || !bindDesc.Name) {
                    continue;
                }

                UINT cbvSize = 0;
                if (bindDesc.Type == D3D_SIT_CBUFFER) {
                    if (auto it = cbufferSizes.find(bindDesc.Name); it != cbufferSizes.end()) {
                        cbvSize = it->second;
                    }
                }

                // DXR のルートシグネチャは全エントリが ALL であることを要求される
                AddBoundResource(
                    bindDesc, D3D12_SHADER_VISIBILITY_ALL, cbvSize, outData.GetShaderName(), outData);
            }
        }
    }


    void ShaderReflectionBuilder::ReflectShader(
        IDxcBlob* shaderBlob,
        D3D12_SHADER_VISIBILITY visibility,
        ShaderReflectionData& outData) {

        assert(dxcUtils_ != nullptr);
        assert(shaderBlob != nullptr);

        // DXCからリフレクションインターフェースを作成
        DxcBuffer reflectionBuffer;
        reflectionBuffer.Ptr = shaderBlob->GetBufferPointer();
        reflectionBuffer.Size = shaderBlob->GetBufferSize();
        reflectionBuffer.Encoding = 0;

        Microsoft::WRL::ComPtr<ID3D12ShaderReflection> reflection;
        HRESULT hr = dxcUtils_->CreateReflection(&reflectionBuffer, IID_PPV_ARGS(reflection.GetAddressOf()));

        if (FAILED(hr)) {
            Logger::GetInstance().Logf(LogLevel::Error, LogCategory::Shader, "{}", "Failed to create shader reflection");
            return;
        }

        // シェーダー情報を取得
        D3D12_SHADER_DESC shaderDesc;
        reflection->GetDesc(&shaderDesc);

        // 定数バッファをリフレクション
        ReflectConstantBuffers(reflection.Get(), visibility, outData);

        // バウンドリソースをリフレクション
        ReflectBoundResources(reflection.Get(), visibility, outData);

        // 入力レイアウトをリフレクション（頂点シェーダーのみ）
        if (visibility == D3D12_SHADER_VISIBILITY_VERTEX) {
            ReflectInputLayout(reflection.Get(), outData);
        }
    }

    void ShaderReflectionBuilder::ReflectConstantBuffers(
        ID3D12ShaderReflection* reflection,
        D3D12_SHADER_VISIBILITY visibility,
        ShaderReflectionData& outData) {

        D3D12_SHADER_DESC shaderDesc;
        reflection->GetDesc(&shaderDesc);

        for (UINT i = 0; i < shaderDesc.ConstantBuffers; ++i) {
            ID3D12ShaderReflectionConstantBuffer* cbuffer = reflection->GetConstantBufferByIndex(i);
            D3D12_SHADER_BUFFER_DESC bufferDesc;
            cbuffer->GetDesc(&bufferDesc);

            // $Globalsは除外（グローバル変数用の内部バッファ）
            if (std::string(bufferDesc.Name).find("$Globals") != std::string::npos) {
                continue;
            }

            ShaderResourceBinding binding;
            binding.name = bufferDesc.Name;
            binding.type = D3D_SIT_CBUFFER;
            binding.size = bufferDesc.Size;
            binding.visibility = visibility;

            // バインドポイントを取得
            D3D12_SHADER_INPUT_BIND_DESC bindDesc;
            bool found = false;
            bool isStructuredBuffer = false;
            for (UINT j = 0; j < shaderDesc.BoundResources; ++j) {
                reflection->GetResourceBindingDesc(j, &bindDesc);
                if (std::string(bindDesc.Name) == bufferDesc.Name) {
                    // StructuredBuffer/RWStructuredBuffer等の場合はスキップ（ReflectBoundResourcesで処理される）
                    // これらは要素構造体のレイアウト取得用に疑似CBufferとしてもリフレクションされてしまうため、
                    // 実際のCBufferではないリソース種別を除外する（本物のCBufferだけがD3D_SIT_CBUFFER）
                    if (bindDesc.Type != D3D_SIT_CBUFFER) {
                        isStructuredBuffer = true;
                        break;
                    }

                    binding.bindPoint = bindDesc.BindPoint;
                    binding.bindCount = bindDesc.BindCount;
                    binding.space = bindDesc.Space;
                    found = true;
                    break;
                }
            }

            if (isStructuredBuffer) {
                continue;
            }

#if CB_REFLECTION_CHECK_ENABLED
            // シェーダーが実際に持っている cbuffer レイアウトと、C++ 側のフィールド表を突き合わせる。
            // C++ 側だけの static_assert では「HLSL でメンバを増やした／並べ替えた」を検出できない。
            Cb::CheckAgainstReflection(cbuffer, bufferDesc, outData.GetShaderName());
#endif

            // BoundResources に無い cbuffer は「宣言はあるがバインドされていない」もの。
            // ここで登録すると bindPoint が既定値の 0 のまま載り、実在する b0 と衝突する
            // （＝幻の b0）。バインドされていない以上ルートパラメータも要らないので捨てる。
            // ConstantBuffer<T> 構文で実際に使われているものは ReflectBoundResources が拾う。
            if (!found) {
                Logger::GetInstance().Logf(LogLevel::WARNING, LogCategory::Shader,
                    "CBV '{}' は BoundResources に無いため登録しません（未使用の宣言）: shader={}",
                    bufferDesc.Name, outData.GetShaderName());
                continue;
            }

            outData.AddCBV(binding);
        }
    }

    void ShaderReflectionBuilder::ReflectBoundResources(
        ID3D12ShaderReflection* reflection,
        D3D12_SHADER_VISIBILITY visibility,
        ShaderReflectionData& outData) {

        D3D12_SHADER_DESC shaderDesc;
        reflection->GetDesc(&shaderDesc);

        for (UINT i = 0; i < shaderDesc.BoundResources; ++i) {
            D3D12_SHADER_INPUT_BIND_DESC bindDesc;
            reflection->GetResourceBindingDesc(i, &bindDesc);
            AddBoundResource(bindDesc, visibility, 0, outData.GetShaderName(), outData);
        }
    }

    void ShaderReflectionBuilder::AddBoundResource(
        const D3D12_SHADER_INPUT_BIND_DESC& bindDesc,
        D3D12_SHADER_VISIBILITY visibility,
        UINT cbvSize,
        const std::string& shaderName,
        ShaderReflectionData& outData) {

        ShaderResourceBinding binding;
        binding.name = bindDesc.Name;
        binding.type = bindDesc.Type;
        binding.bindPoint = bindDesc.BindPoint;
        binding.bindCount = bindDesc.BindCount;
        binding.space = bindDesc.Space;
        binding.visibility = visibility;
        binding.size = cbvSize;

        switch (bindDesc.Type) {
        case D3D_SIT_TEXTURE:
        case D3D_SIT_STRUCTURED:
        case D3D_SIT_BYTEADDRESS:
        case D3D_SIT_TBUFFER:
        case D3D_SIT_RTACCELERATIONSTRUCTURE:
            // SRV (Texture, StructuredBuffer, ByteAddressBuffer, tbuffer, TLAS)
            // TLAS を落とすとインライン RayQuery と DXR が黙って壊れるのでここに含める
            outData.AddSRV(binding);
            break;

        case D3D_SIT_UAV_RWTYPED:
        case D3D_SIT_UAV_RWSTRUCTURED:
        case D3D_SIT_UAV_RWBYTEADDRESS:
        case D3D_SIT_UAV_APPEND_STRUCTURED:
        case D3D_SIT_UAV_CONSUME_STRUCTURED:
        case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
        case D3D_SIT_UAV_FEEDBACKTEXTURE:
            // UAV (RWTexture, RWStructuredBuffer等)
            outData.AddUAV(binding);
            break;

        case D3D_SIT_SAMPLER:
            // Sampler
            outData.AddSampler(binding);
            break;

        case D3D_SIT_CBUFFER:
            // ConstantBuffer<T>構文の場合、ConstantBuffersに含まれない可能性があるため
            // ここで処理する
            outData.AddCBV(binding);
            break;

        default:
            // 未知の種別を黙って捨てるとルートシグネチャからリソースが 1 個消えるだけで、
            // エラーも警告も出ないまま描画が壊れる。必ず気付けるようにログへ出す。
            Logger::GetInstance().Logf(LogLevel::WARNING, LogCategory::Shader,
                "未対応のリソース種別のため無視しました: name={} type={} shader={}",
                bindDesc.Name, static_cast<int>(bindDesc.Type), shaderName);
            break;
        }
    }

    void ShaderReflectionBuilder::ReflectInputLayout(
        ID3D12ShaderReflection* reflection,
        ShaderReflectionData& outData) {

        D3D12_SHADER_DESC shaderDesc;
        reflection->GetDesc(&shaderDesc);

        for (UINT i = 0; i < shaderDesc.InputParameters; ++i) {
            D3D12_SIGNATURE_PARAMETER_DESC paramDesc;
            reflection->GetInputParameterDesc(i, &paramDesc);

            // システム値は除外（SV_VertexID等）
            if (paramDesc.SystemValueType != D3D_NAME_UNDEFINED) {
                continue;
            }

            InputElementInfo element;
            element.semanticName = paramDesc.SemanticName;
            element.semanticIndex = paramDesc.SemanticIndex;
            element.format = GetDXGIFormat(paramDesc.ComponentType, paramDesc.Mask);
            element.inputSlot = 0;  // 基本的には0
            element.alignedByteOffset = D3D12_APPEND_ALIGNED_ELEMENT;

            outData.AddInputElement(element);
        }
    }

    DXGI_FORMAT ShaderReflectionBuilder::GetDXGIFormat(
        D3D_REGISTER_COMPONENT_TYPE componentType,
        BYTE mask) {

        // マスクからコンポーネント数を計算
        UINT componentCount = 0;
        if (mask & 0x1) componentCount++;
        if (mask & 0x2) componentCount++;
        if (mask & 0x4) componentCount++;
        if (mask & 0x8) componentCount++;

        // 型とコンポーネント数からフォーマットを決定
        switch (componentType) {
        case D3D_REGISTER_COMPONENT_FLOAT32:
            switch (componentCount) {
            case 1: return DXGI_FORMAT_R32_FLOAT;
            case 2: return DXGI_FORMAT_R32G32_FLOAT;
            case 3: return DXGI_FORMAT_R32G32B32_FLOAT;
            case 4: return DXGI_FORMAT_R32G32B32A32_FLOAT;
            }
            break;

        case D3D_REGISTER_COMPONENT_UINT32:
            switch (componentCount) {
            case 1: return DXGI_FORMAT_R32_UINT;
            case 2: return DXGI_FORMAT_R32G32_UINT;
            case 3: return DXGI_FORMAT_R32G32B32_UINT;
            case 4: return DXGI_FORMAT_R32G32B32A32_UINT;
            }
            break;

        case D3D_REGISTER_COMPONENT_SINT32:
            switch (componentCount) {
            case 1: return DXGI_FORMAT_R32_SINT;
            case 2: return DXGI_FORMAT_R32G32_SINT;
            case 3: return DXGI_FORMAT_R32G32B32_SINT;
            case 4: return DXGI_FORMAT_R32G32B32A32_SINT;
            }
            break;
        }

        return DXGI_FORMAT_UNKNOWN;
    }
}


