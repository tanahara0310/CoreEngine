#pragma once
#include "IDirectInputDevice.h"
#include <wrl/client.h>
#include <cstdint>

namespace CoreEngine
{
/// @brief キーボード入力クラス
class KeyboardInput : public IDirectInputDevice {
public:
    /// @brief 初期化
    /// @param directInput DirectInputオブジェクト
    /// @param hwnd ウィンドウハンドル
    void Initialize(IDirectInput8* directInput, HWND hwnd) override;

    /// @brief 更新処理
    void Update() override;

    /// @brief 全キーを離している状態にする
    void Reset() override;

    /// @brief キーが押されてるかどうか
    /// @param keyNumber キー番号 (0-255)
    bool IsKeyPressed(uint8_t keyNumber) const;

    /// @brief キーが押された瞬間かどうか
    /// @param keyNumber キー番号
    bool IsKeyTriggered(uint8_t keyNumber) const;

    /// @brief キーが離された瞬間かどうか
    /// @param keyNumber キー番号
    bool IsKeyReleased(uint8_t keyNumber) const;

#ifdef CORE_EDITOR
    /// @brief 外から押したことにするキーを決める
    /// @details 次の Update（窓が前面にないときは Reset）から、本物のキーと重ねて効く。
    void SetInjected(uint8_t keyNumber, bool pressed);

    /// @brief 外から押したことにしたキーを全部離す
    void ClearInjected();
#endif

private:
#ifdef CORE_EDITOR
    /// @brief 外から押したことにしたキーを今の状態へ重ねる
    void ApplyInjected();

    BYTE injected_[256] = {}; ///< 外から押したことにしたキー
    bool hasInjected_ = false;
#endif

    Microsoft::WRL::ComPtr<IDirectInputDevice8> keyboard_; ///< キーボードデバイス
    BYTE key_[256] = {}; ///< 現在のキーの状態
    BYTE preKey_[256] = {}; ///< 1フレーム前のキーの状態
};
}
