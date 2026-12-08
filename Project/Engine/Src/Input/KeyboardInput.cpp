#include "pch.h"
#include "KeyboardInput.h"

#include <algorithm> // std::copy を使用するために追加
#include <cassert>


#pragma comment(lib, "dinput8.lib")
#pragma comment(lib, "dxguid.lib")


namespace CoreEngine
{
void KeyboardInput::Initialize(IDirectInput8* directInput, HWND hwnd)
{
    HRESULT result;

    // キーボードデバイスの生成
    result = directInput->CreateDevice(GUID_SysKeyboard, keyboard_.GetAddressOf(), NULL);
    assert(SUCCEEDED(result));

    // 入力データ形式のセット
    result = keyboard_->SetDataFormat(&c_dfDIKeyboard);
    assert(SUCCEEDED(result));

    // 排他制御レベルのセット
    result = keyboard_->SetCooperativeLevel(hwnd, DISCL_FOREGROUND | DISCL_NONEXCLUSIVE | DISCL_NOWINKEY);
    assert(SUCCEEDED(result));
}

void KeyboardInput::Update()
{
    // 前のキーの状態を保存
    std::copy(std::begin(key_), std::end(key_), std::begin(preKey_));

    // キーボードの状態を取得開始
    HRESULT hr = keyboard_->Acquire();
    if (hr == DIERR_INPUTLOST) {
        hr = keyboard_->Acquire();
    }

    // キーボードの状態を取得
    if (SUCCEEDED(hr)) {
        hr = keyboard_->GetDeviceState(sizeof(key_), key_);
    }

    // 取り込めなかったときに前の状態が残ると、押しっぱなしとして扱われる
    if (FAILED(hr)) {
        std::fill(std::begin(key_), std::end(key_), static_cast<BYTE>(0));
    }

#ifdef CORE_EDITOR
    ApplyInjected();
#endif
}

void KeyboardInput::Reset()
{
    std::copy(std::begin(key_), std::end(key_), std::begin(preKey_));
    std::fill(std::begin(key_), std::end(key_), static_cast<BYTE>(0));

#ifdef CORE_EDITOR
    ApplyInjected();
#endif
}

#ifdef CORE_EDITOR
void KeyboardInput::SetInjected(uint8_t keyNumber, bool pressed)
{
    injected_[keyNumber] = pressed ? static_cast<BYTE>(0x80) : static_cast<BYTE>(0);
    hasInjected_ = std::any_of(std::begin(injected_), std::end(injected_), [](BYTE value) { return value != 0; });
}

void KeyboardInput::ClearInjected()
{
    std::fill(std::begin(injected_), std::end(injected_), static_cast<BYTE>(0));
    hasInjected_ = false;
}

void KeyboardInput::ApplyInjected()
{
    if (!hasInjected_) {
        return;
    }
    for (size_t i = 0; i < std::size(key_); ++i) {
        key_[i] |= injected_[i];
    }
}
#endif

bool KeyboardInput::IsKeyPressed(uint8_t keyNumber) const
{
    return (key_[keyNumber] & 0x80);
}

bool KeyboardInput::IsKeyTriggered(uint8_t keyNumber) const
{
    return (key_[keyNumber] & 0x80) && !(preKey_[keyNumber] & 0x80);
}

bool KeyboardInput::IsKeyReleased(uint8_t keyNumber) const
{
    return !(key_[keyNumber] & 0x80) && (preKey_[keyNumber] & 0x80);
}
}
