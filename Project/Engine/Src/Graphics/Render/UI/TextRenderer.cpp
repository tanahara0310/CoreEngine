#include "pch.h"
#include "TextRenderer.h"

#include "Graphics/RHI/GraphicsCore.h"
#include "Utility/FrameRate/Time.h"
#include "Utility/Logger/Logger.h"

#include <cstdint>
#include <iterator>

namespace CoreEngine
{
    namespace
    {
        namespace TextBind {
            /// @brief MsdfText.VS.hlsl / MsdfText.PS.hlsl の契約
            enum Slot : size_t { gBatch, gAtlas, Count };
            inline constexpr ShaderBindingDecl kDecls[] = {
                { "gBatch", ShaderBindingType::CBV, BindingUsage::Required },
                { "gAtlas", ShaderBindingType::SRV, BindingUsage::Required },
            };
            static_assert(std::size(kDecls) == Slot::Count, "kDecls と Slot の並びがずれている");
        }
    }

    std::span<const ShaderBindingDecl> TextRenderer::GetBindingDecls() const
    {
        return TextBind::kDecls;
    }

    void TextRenderer::Initialize(ID3D12Device* device)
    {
        // PSO / ルートシグネチャは UIRenderer の実装をそのまま使う
        // （差し替えるのは GetVertexShaderPath 等のフックだけ）
        UIRenderer::Initialize(device);

        batch_.Initialize(device, "Failed to create MsdfText shared index buffer");
    }

    void TextRenderer::BeginPass(ID3D12GraphicsCommandList* cmdList, BlendMode blendMode)
    {
        // ブレンドモードが変わるとここが再度呼ばれて PSO が差し替わる。
        // 積んであるぶんは今の設定で描き切ってから切り替える
        Flush();

        UIRenderer::BeginPass(cmdList, blendMode);
        cmdList_ = cmdList;
    }

    void TextRenderer::EndPass()
    {
        Flush();

        // 1 フレーム（1 パス）の集計を確定させる
        batch_.EndFrame();

        // 1 フレームに描いた全パスの合計が、前に出した値から変わったときだけ残す（毎フレームは出さない）
        const uint64_t frame = Time::FrameCount();
        if (frame != countingFrame_) {
            if (frameDrawCalls_ > 0 && frameDrawCalls_ != loggedDrawCalls_) {
                loggedDrawCalls_ = frameDrawCalls_;
                Logger::GetInstance().Logf(LogLevel::Info, LogCategory::Graphics,
                    "MsdfText: テキスト描画 {} ドローコール / {} グリフ（バッチング後）",
                    frameDrawCalls_, frameGlyphs_);
            }
            countingFrame_ = frame;
            frameDrawCalls_ = 0;
            frameGlyphs_ = 0;
        }
        frameDrawCalls_ += batch_.GetLastFrameDrawCallCount();
        frameGlyphs_ += batch_.GetLastFrameGlyphCount();

        cmdList_ = nullptr;

        UIRenderer::EndPass();
    }

    void TextRenderer::Submit(const MsdfFont* font,
        const TextGlyphVertex* glyphVertices, size_t vertexCount,
        const Matrix4x4& world,
        const TextDrawStyle& style,
        const UIRect* clip)
    {
        if (!font || !glyphVertices || vertexCount == 0) { return; }

        // フォントが変わるとアトラス（ディスクリプタ）も定数も変わるので、
        // ここでバッチを切る。UI は 1 フォントで作ることが多いので実質 1 本にまとまる
        if (batch_.GetFont() && batch_.GetFont() != font) {
            Flush();
        }

        // 切る四角が変わったら、積んだ分を描いてから切る四角を差し替える
        const bool clipped = clip != nullptr;
        const bool clipChanged = clipped != batchClipped_
            || (clipped && (clip->min.x != batchClip_.min.x || clip->min.y != batchClip_.min.y
                || clip->max.x != batchClip_.max.x || clip->max.y != batchClip_.max.y));
        if (clipChanged) {
            if (!batch_.IsEmpty()) {
                Flush();
            }
            batchClipped_ = clipped;
            batchClip_ = clipped ? *clip : UIRect{};
        }

        // 共有インデックスバッファの長さを超えるなら、いったん描いてから続ける
        if (batch_.WouldOverflow(vertexCount)) {
            Flush();
        }

        batch_.Append(font, glyphVertices, vertexCount, world, style);
    }

    void TextRenderer::Flush()
    {
        GraphicsCore* graphicsCore = GetGraphicsCore();
        if (batch_.IsEmpty() || !cmdList_ || !batch_.GetFont() || !graphicsCore) {
            batch_.Clear();
            return;
        }

        ApplyClip(cmdList_, batchClipped_ ? &batchClip_ : nullptr);

        const BindingTable& bindings = GetBindings();
        batch_.Draw(cmdList_, graphicsCore->GetUploadRing(), CalculateProjectionMatrix(),
            bindings[TextBind::gBatch], bindings[TextBind::gAtlas]);
    }
}
