#pragma once

#include <array>
#include <d3d12.h>
#include <string>
#include <string_view>
#include <vector>

#include "Light.h"
#include "LightData.h"
#include "LightBufferManager.h"
#include "LightEmissionLibrary.h"
#include "LightGrid.h"
#include "Graphics/RootSignature/RootSlot.h"

namespace CoreEngine
{
    class DescriptorAllocator;
    class GraphicsCore;
    class ShaderBinder;
    class ShaderProgramCache;
    struct ViewInfo;

    /// @brief ライトマネージャー（ライトの管理と制御を担当）
    /// @details オーサリングは統一 Light 構造体＋世代付き LightHandle で行い、
    ///          UpdateAll() が GPU 転送用の型別構造体へ変換する。
    /// @note ディレクショナルライトの転送順は大気の太陽を先頭にした正準順
    ///       （RT シャドウマスクとシェーダー側配列の対応を保証するため）。
    class LightManager {
    public:
        static constexpr uint32_t MAX_DIRECTIONAL_LIGHTS = 4;
        /// @brief 点光源・スポット・エリアを合わせた最大数
        static constexpr uint32_t MAX_LOCAL_LIGHTS = 4096;
        static constexpr uint32_t MAX_TOTAL_LIGHTS = MAX_DIRECTIONAL_LIGHTS + MAX_LOCAL_LIGHTS;

    public:
        /// @brief 初期化
        /// @param graphics GPU のバッファと SRV を作る先
        /// @param shaderPrograms ライトの格子を作る計算シェーダの読み込み元
        void Initialize(GraphicsCore& graphics, ShaderProgramCache* shaderPrograms);

        /// @brief 全てのライトを更新（オーサリング表現 → GPU へ渡す値への変換）
        void UpdateAll();

        /// @brief 値の変わったライトを GPU へ写し、このビューのライトの格子を作る（ライトを読むパスより先に呼ぶ）
        /// @param width 描画の幅 [画素]
        /// @param height 描画の高さ [画素]
        void PrepareView(ID3D12GraphicsCommandList* cmdList, const ViewInfo& view, uint32_t width, uint32_t height);

        // ==================== ライトの生成・破棄・参照 ====================

        /// @brief 種類ごとの既定値（物理単位）を設定する
        /// @note ライトの既定値の単一情報源。`LightComponent` も足した直後の値をここから取る。
        static void SetupDefaults(Light& light, LightType type);

        /// @brief ライトを生成する
        /// @param type ライトの種類
        /// @param name エディタ表示名（空なら "Point 1" のように自動命名）
        /// @return 生成されたライトのハンドル（種類ごとの最大数を超えた場合は警告を出して無効ハンドル）
        LightHandle CreateLight(LightType type, std::string name = {});

        /// @brief ライトを破棄する
        /// @return 破棄できた場合 true（無効ハンドル・破棄済みの場合 false）
        bool DestroyLight(LightHandle handle);

        /// @brief ライトの種類を変える
        /// @return 変えられたら true。無効ハンドルのときと、変える先の種類が最大数に達しているとき
        ///         （警告を出す）は false で、種類は変わらない。点光源・スポット・エリアの間はいつでも変えられる
        bool ChangeType(LightHandle handle, LightType type);

        /// @brief ハンドルからライトを引く（破棄済み・無効ハンドル・世代が古ければ nullptr）
        /// @note ポインタの保持は不可。ハンドルを保持し、フレームごとに引き直すこと。
        ///       値を書くのは持ち主の `LightComponent` だけ（`UpdateLight` を通す）。
        const Light* GetLight(LightHandle handle) const;

        /// @brief ライトの値を書く（種類と名前は残す。種類は ChangeType、名前は SetLightName で変える）
        /// @return 無効ハンドルなら false
        bool UpdateLight(LightHandle handle, Light values);

        /// @brief ライトの表示名を変える
        void SetLightName(LightHandle handle, std::string name);

        /// @brief 名前でライトを検索する（同名がある場合は最初の1つ）
        LightHandle FindLightByName(std::string_view name) const;

        /// @brief 指定種類のライト数を取得する
        uint32_t GetLightCount(LightType type) const;

        /// @brief 指定種類の最大ライト数を取得する（点光源・スポット・エリアは、3 種類を合わせた数）
        static uint32_t GetMaxLightCount(LightType type);

        /// @brief 指定種類のライトをもう 1 灯置けるか
        bool HasRoomFor(LightType type) const;

        // ==================== ディレクショナルライトの正準順アクセス ====================

        /// @brief ディレクショナルライトを正準順（GPU 転送順。0 = メイン/太陽）で取得
        /// @return ライトへのポインタ（範囲外の場合はnullptr）
        const Light* GetDirectionalLight(size_t index) const;

        /// @brief 点光源・スポット・エリアのライトを、GPU の表の行の順に列挙する
        /// @param body `(LightHandle handle, const Light& light)`。handle.index が、GPU の表（gLocalLights）の行の番号
        template <class Body>
        void ForEachLocalLight(Body&& body) const
        {
            for (size_t i = 0; i < slots_.size(); ++i) {
                const Slot& slot = slots_[i];
                if (slot.alive && slot.light.type != LightType::Directional) {
                    body(LightHandle{ static_cast<uint16_t>(i), slot.generation }, slot.light);
                }
            }
        }

        /// @brief 大気散乱の太陽として使用するディレクショナルライトのハンドル
        /// @return isAtmosphereSun が立っている最初のライト。
        ///         無ければ最初のディレクショナルライトへフォールバック、それも無ければ無効ハンドル
        LightHandle GetAtmosphereSunHandle() const;

        /// @brief 大気散乱の月（第2大気ライト）として使用するディレクショナルライトのハンドル
        /// @return isAtmosphereMoon が立っている最初のライト。太陽と違いフォールバックは無い
        ///         （月はオプトイン。無ければ無効ハンドル = 月なし）
        LightHandle GetAtmosphereMoonHandle() const;

        /// @brief 大気散乱の太陽（無ければ nullptr）
        const Light* GetAtmosphereSunLight() const { return GetLight(GetAtmosphereSunHandle()); }

        /// @brief 大気散乱の月（無ければ nullptr）
        const Light* GetAtmosphereMoonLight() const { return GetLight(GetAtmosphereMoonHandle()); }

        // ==================== 大気透過率（Transmittance on Light） ====================

        /// @brief 太陽ライトへ適用する大気透過率を設定する（AtmosphereManager が毎フレーム呼ぶ）
        /// @details authored なライトデータは変更せず、GPU 転送時のコピーの color へ乗算される
        ///          （UE の Transmittance on light color 相当）。大気非アクティブ時は {1,1,1}。
        void SetAtmosphereSunTransmittance(const Vector3& transmittance) {
            atmosphereSunTransmittance_ = transmittance;
        }

        /// @brief 太陽ライトへ適用中の大気透過率を取得する
        const Vector3& GetAtmosphereSunTransmittance() const { return atmosphereSunTransmittance_; }

        /// @brief 月ライトへ適用する大気透過率を設定する（太陽版と同じ配管。月の出入りの減光・赤方偏移）
        void SetAtmosphereMoonTransmittance(const Vector3& transmittance) {
            atmosphereMoonTransmittance_ = transmittance;
        }

        /// @brief 月ライトへ適用中の大気透過率を取得する
        const Vector3& GetAtmosphereMoonTransmittance() const { return atmosphereMoonTransmittance_; }

        /// @brief 大気透過率を適用した実効色（RGB）を取得する
        /// @details GPU 転送値と同じ色。CPU 側でライト色を直接参照する箇所
        ///          （水面コースティクス等）はこれを使うことで日没の減光・赤方偏移に追従する。
        ///          大気の太陽・月でないライトはそのままの色を返す。
        Vector3 GetEffectiveLightColorRGB(const Light& light) const;

        // ==================== その他 ====================

        /// @brief 全てのライトをクリア（シーン切り替え時に使用）
        void ClearAllLights();

        /// @brief ライトの向きに垂直な 2 本の軸（発光面の右と上）を求める
        /// @details GPU 転送と可視化で同じ軸を使うための共通ヘルパー。Light::right が 0 なら向きから決める
        static void ComputeLightBasis(const Light& light, Vector3& outRight, Vector3& outUp);

        /// @brief 種類の標準の単位（平行光源 = lx、点光源とスポット = cd、エリア = nt）で表した強さ
        float GetStandardIntensity(const Light& light) const;

        /// @brief ライトが使う配光と、発光面に貼る絵
        LightEmissionLibrary& GetEmissions() { return emissions_; }
        const LightEmissionLibrary& GetEmissions() const { return emissions_; }

        /// @brief スポットの外角と内角の cos を求める（内角が外角より大きい値は外角へ寄せる）
        /// @details GPU 転送とボリュメトリックフォグで同じ角度を使うための共通ヘルパー
        static void ComputeSpotConeCosines(const Light& light, float& outCosOuter, float& outCosInner);

        // ==================== GPU バインディング ====================

        /// @brief コマンドリストにライトをセット（ShaderBinder 経由）
        /// @note 差し方は RootSlot の種別から決まる。差した記録が binder に残るので
        ///       ShaderBinder::ValidateBeforeDraw() の取りこぼし検出が効く。
        void SetLightsToCommandList(
            ShaderBinder& binder,
            RootSlot lightCounts,
            RootSlot directionalLights,
            RootSlot localLights,
            RootSlot gridList,
            RootSlot gridCells,
            RootSlot lightProfiles,
            RootSlot shadowVolume
        );

        /// @brief ライトカウントバッファのGPU仮想アドレスを取得
        D3D12_GPU_VIRTUAL_ADDRESS GetLightCountsGPUAddress() const;

        /// @brief ディレクショナルライトSRVのGPUハンドルを取得
        D3D12_GPU_DESCRIPTOR_HANDLE GetDirectionalLightsSRVHandle() const;

        /// @brief 点光源・スポット・エリアの表の SRV の GPU ハンドルを取得
        D3D12_GPU_DESCRIPTOR_HANDLE GetLocalLightsSRVHandle() const;

        /// @brief 霧・半透明の物・粒が読む影の格子を、この後のパスへ渡す（次の PrepareView で消える）
        /// @param constants 影の格子の引き方を書き足した、GetGrid().GetScreenConstants() の写し
        void SetShadowVolume(D3D12_GPU_DESCRIPTOR_HANDLE srv, const LightCounts& constants);

        /// @brief 影の格子（渡されていなければ 0。そのときの定数は、影の格子を読まない値になっている）
        D3D12_GPU_DESCRIPTOR_HANDLE GetShadowVolumeSRVHandle() const { return shadowVolumeSRV_; }

        /// @brief このフレームのライトの格子（PrepareView の後に読む）
        const LightGrid& GetGrid() const { return grid_; }

    private:
        /// @brief ライト1個分のスロット（インデックス安定・世代でダングリング検出）
        struct Slot {
            Light light;
            uint16_t generation = 0;
            bool alive = false;
        };

        /// @brief ハンドルが生きているスロットを指しているか
        bool IsAlive(LightHandle handle) const;

        /// @brief ハンドルのライト（書き換え用。無効なら nullptr）
        Light* FindMutableLight(LightHandle handle);

        /// @brief ディレクショナルライトの正準順スロットインデックスを収集する
        /// @details 生成順を基本に、大気の太陽（無ければ先頭）を先頭へ移動した順。
        ///          GPU 転送・GetDirectionalLight・RT シャドウのインデックスがこの順で一致する。
        std::vector<uint16_t> CollectDirectionalSlotsCanonical() const;

        /// @brief 空いている、いちばん番号の小さいスロットを取る（無ければ足す）
        /// @return 総最大数に達していれば slots_.size() 以上の値
        size_t AcquireSlot();

        /// @brief スロットのライトを消す
        void ReleaseSlot(size_t index);

        std::vector<Slot> slots_;
        size_t firstFreeHint_ = 0;                 ///< これより小さい番号のスロットは全部使われている
        std::array<uint32_t, 4> typeCounts_{};     ///< 種類ごとの、生きているライトの数
        bool hasWarnedLocalFull_ = false;          ///< 点光源・スポット・エリアが最大数に達した警告を出したか

        /// @brief 太陽ライトの GPU 転送色へ乗算する大気透過率（大気非アクティブ時は {1,1,1}）
        Vector3 atmosphereSunTransmittance_ = { 1.0f, 1.0f, 1.0f };

        /// @brief 月ライトの GPU 転送色へ乗算する大気透過率（月なし・大気非アクティブ時は {1,1,1}）
        Vector3 atmosphereMoonTransmittance_ = { 1.0f, 1.0f, 1.0f };

        LightBufferManager bufferManager_;
        LightEmissionLibrary emissions_;
        LightGrid grid_;
        D3D12_GPU_DESCRIPTOR_HANDLE shadowVolumeSRV_{};
        const DescriptorAllocator* descriptors_ = nullptr;
    };
}
