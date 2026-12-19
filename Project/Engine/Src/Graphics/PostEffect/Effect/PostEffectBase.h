#pragma once
#include <d3d12.h>
#include <cstdint>
#include <string>
#include <string_view>
#include <memory>
#include <type_traits>
#include <vector>

#include "Graphics/RHI/GraphicsCore.h"
#include "Graphics/Shader/CBufferLayout.h"
#include "Graphics/RootSignature/RootSignatureManager.h"
#include "Graphics/RootSignature/RootSignatureConfig.h"
#include "Graphics/Shader/ShaderProgram.h"
#include "Graphics/PostEffect/Effect/PostEffectStage.h"
#include "Graphics/PostEffect/Effect/PostEffectFrameContext.h"
#include "Utility/CVar/CVar.h"


namespace CoreEngine {

    /// @brief ポストエフェクトの実行方式
    enum class PostEffectExecutionType {
        Graphics, ///< グラフィクスパイプライン（VS+PS）
        Compute,  ///< コンピュートパイプライン（CS）
    };

    class ShaderReflectionData;
    class PostEffectGraphBuilder;

    /// @brief エフェクトが要求する追加入力 1 件
    /// @details 依存をエフェクト自身の宣言として表現するための記述子。
    ///          宣言分は PostEffectPass が RenderGraph へ Read 登録するのでバリアと実行順が保証される。
    /// @warning 宣言せずに直接読むとグラフから見えない依存になり、状態遷移が保証されない
    struct PostEffectInputBinding {
        const char* slot        = nullptr; ///< シェーダー側リソース名（例 "gDepth"）
        const char* logicalName = nullptr; ///< Blackboard 論理名（FrameBlackboard::SceneDepth 等）
        bool        required    = true;    ///< 解決できないときエフェクトごとスキップするか
    };

    /// @brief ポストエフェクト共通基底クラス
    /// @details PS/CS 両方に共通する状態・メソッドのみを管理する
    class PostEffectBase {
    public:
        /// @brief シェーダーのコンパイル／リフレクションを行うキャッシュを注入する
        /// @note Initialize() の前に呼ぶこと。PostEffectManager が自動で行う。
        void SetShaderProgramCache(ShaderProgramCache* cache) { shaderProgramCache_ = cache; }

        virtual ~PostEffectBase() = default;

        /// @brief 初期化
        virtual void Initialize(GraphicsCore* dxCommon) = 0;

        /// @brief グラフィクスパイプラインによる描画（PS派生クラスで実装）
        virtual void Draw(D3D12_GPU_DESCRIPTOR_HANDLE /*inputSrvHandle*/) {}

        /// @brief バックバッファ(_SRGB)への最終描画（PS派生クラスで実装）
        virtual void DrawToBackBuffer(D3D12_GPU_DESCRIPTOR_HANDLE /*inputSrvHandle*/) {}

        /// @brief コンピュートシェーダーによるエフェクト実行（CS派生クラスで実装）
        /// @param inputSrvHandle  入力テクスチャのSRVハンドル
        /// @param outputUavHandle 出力テクスチャのUAVハンドル
        /// @param width           出力幅
        /// @param height          出力高さ
        virtual void Dispatch(
            D3D12_GPU_DESCRIPTOR_HANDLE /*inputSrvHandle*/,
            D3D12_GPU_DESCRIPTOR_HANDLE /*outputUavHandle*/,
            uint32_t /*width*/,
            uint32_t /*height*/) {}

        /// @brief エフェクトの実行方式を返す
        virtual PostEffectExecutionType GetExecutionType() const = 0;

        /// @brief 所属するパイプライン段を返す
        /// @details 既定は演出系を想定した PostTonemap。
        ///          光学現象（ブルーム・色収差・口径食）と露出・グレーディングは SceneHDR、
        ///          トーンマッパ本体は Tonemap を返すこと。
        ///          チェーン順の妥当性は PostEffectManager::ValidateChain() が検証する。
        virtual PostEffectStage GetStage() const { return PostEffectStage::PostTonemap; }

        /// @brief ImGuiでパラメータを調整する関数
        virtual void DrawImGui() {}

        /// @brief フレーム開始時に呼ばれる。行列・時間・シーン状態の取り込みはここで行う
        /// @details エフェクトが「自分に必要な値を自分で取りに行く」ための唯一の入口。
        ///          パイプライン側（PostEffectPass / RenderPipeline）にエフェクト名の分岐を
        ///          書きたくなったら、それはこの関数の使い漏らしである。
        /// @param ctx 今フレームの文脈
        virtual void PrepareFrame(const PostEffectFrameContext& /*ctx*/) {}

        /// @brief このフレームにパスを積むか
        /// @details PrepareFrame の後に呼ばれる。false を返したフレームはチェーンから外し、
        ///          前段の出力をそのまま次段へ渡す（BuildPasses は呼ばれない）。
        virtual bool IsActiveThisFrame() const { return true; }

        /// @brief 入力色以外に読みたい論理リソースを申告する
        /// @details 申告分は RenderGraph へ Read として登録され、GetExtraInput() から取れる。
        /// @note required=true が解決できないフレームは、このエフェクトごとスキップされる
        virtual void DeclareExtraInputs(std::vector<PostEffectInputBinding>& /*out*/) const {}

        /// @brief 解決済みの追加入力を登録する
        /// @note PostEffectPass が実行直前に呼ぶ。エフェクト側からは呼ばない
        void SetResolvedExtraInput(const char* slot, D3D12_GPU_DESCRIPTOR_HANDLE srvHandle);

        /// @brief 解決済み追加入力をクリアする
        /// @note PostEffectPass が解決を始める前に呼ぶ
        void ClearResolvedExtraInputs() { resolvedExtraInputs_.clear(); }

        /// @brief 自分のパス群を RenderGraph へ積む
        /// @details 既定実装は「入力1・出力1の単一パス」を積み、従来どおり Dispatch / Draw を呼ぶ。
        ///          つまり**これを上書きしないエフェクトは無改修のまま動く**。
        ///          ミップチェーンやピラミッド分解のように多段が必要なエフェクトだけが上書きする。
        /// @param builder パスと一時リソースを積むためのファサード
        virtual void BuildPasses(PostEffectGraphBuilder& builder);

        /// @brief エフェクトの有効/無効を設定
        virtual void SetEnabled(bool enabled)
        {
            if (CVar<bool>* cvar = GetEnabledCVar()) {
                cvar->Set(enabled);
                return;
            }
            enabled_ = enabled;
        }

        /// @brief エフェクトが有効かどうかを取得
        virtual bool IsEnabled() const
        {
            if (const CVar<bool>* cvar = GetEnabledCVar()) {
                return cvar->Get();
            }
            return enabled_;
        }

        /// @brief 常時有効なエフェクトかどうかを取得（無効化不可）
        virtual bool IsAlwaysEnabled() const { return false; }

        /// @brief 有効/無効を保持する CVar（"r.<Effect>.Enabled"）を返す
        /// @details 派生が自分のファイルスコープ CVar を返すと、有効状態が UI・保存・コンソールに載る。
        /// @note 常時有効なエフェクトは nullptr のままでよい
        virtual CVar<bool>* GetEnabledCVar() const { return nullptr; }

    protected:
        virtual std::string GetEffectName() const { return "PostEffect"; }

        /// @brief ルートシグネチャ構築前に呼ばれる設定フック
        virtual void OnConfigureRootSignature(RootSignatureConfig& /*config*/) {}

        /// @brief DeclareExtraInputs で申告したスロットの SRV を取り出す
        /// @param slot DeclareExtraInputs で指定したシェーダーリソース名
        /// @return 解決済み SRV。未解決なら ptr == 0
        D3D12_GPU_DESCRIPTOR_HANDLE GetExtraInput(const char* slot) const;

        /// @brief 定数を記録中のフレームの UploadRing へ置き、ルートへ渡す GPU アドレスを返す（失敗時は 0）
        /// @note 置いた場所はそのフレームの記録中だけ有効。フレームをまたいで持ち越さないこと
        template <class T>
        D3D12_GPU_VIRTUAL_ADDRESS UploadConstants(const T& constants) const
        {
            static_assert(std::is_trivially_copyable_v<T>, "定数は trivially copyable であること");
            return UploadConstantBytes(&constants, static_cast<uint32_t>(sizeof(T)));
        }

        /// @brief バイト列を記録中のフレームの UploadRing へ置き、GPU アドレスを返す（失敗時は 0）
        D3D12_GPU_VIRTUAL_ADDRESS UploadConstantBytes(const void* data, uint32_t size) const;

        /// @brief フィールド表が示す HLSL のオフセットへ並べ直して UploadRing へ置き、GPU アドレスを返す（失敗時は 0）
        /// @note C++ 側の並びが HLSL と違う構造体（CB_VERIFY_TYPES で検査するもの）に使う
        template <class T, size_t N>
        D3D12_GPU_VIRTUAL_ADDRESS UploadConstants(const T& constants, const Cb::Field (&fields)[N]) const
        {
            return UploadConstantFields(&constants, fields, N, static_cast<uint32_t>(Cb::HlslSizeOf(fields)));
        }

        /// @brief UploadConstants（フィールド表つき）の本体
        D3D12_GPU_VIRTUAL_ADDRESS UploadConstantFields(
            const void* src, const Cb::Field* fields, size_t count, uint32_t hlslSize) const;

#ifdef CORE_EDITOR
        /// @brief 調整 UI の始まり（ID を積み、有効か無効かを出す）
        void BeginEffectImGui(const char* id) const;

        /// @brief 区切り線と「デフォルトに戻す」ボタンを出し、押されたら接頭辞の CVar を既定値へ戻す
        /// @return 押されたら true
        bool DrawResetDefaultsImGui(std::string_view cvarPrefix) const;

        /// @brief 調整 UI の終わり（ID を外す）
        /// @param warnWhenDisabled 無効のときに、パラメータは調整できる旨の注意を出すか
        void EndEffectImGui(bool warnWhenDisabled = false) const;

        /// @brief 状態・CVar の木・「デフォルトに戻す」だけの調整 UI を出す
        void DrawCVarEffectImGui(const char* id, std::string_view cvarPrefix, bool warnWhenDisabled = false) const;
#endif // CORE_EDITOR

        GraphicsCore* graphicsCore_ = nullptr;
        std::unique_ptr<RootSignatureManager> rootSignatureManager_;

        /// @brief コンパイルとリフレクションの窓口（PostEffectManager が Initialize 前に注入）
        ShaderProgramCache* shaderProgramCache_ = nullptr;
        /// @brief 使っているプログラム（所有者は ShaderProgramCache）
        const ShaderProgram* shaderProgram_ = nullptr;
        /// @brief シェーダーリフレクションデータ（shaderProgram_ が持つ実体への参照）
        const ShaderReflectionData* reflectionData_ = nullptr;
        bool enabled_ = true;

    private:
        /// @brief 解決済み追加入力 1 件
        struct ResolvedExtraInput {
            std::string_view            slot; ///< 文字列リテラル（静的記憶域）を指す
            D3D12_GPU_DESCRIPTOR_HANDLE srv{};
        };

        /// @brief 実行直前に PostEffectPass が埋める。件数が少ないため線形探索で十分
        std::vector<ResolvedExtraInput> resolvedExtraInputs_;
    };
}
