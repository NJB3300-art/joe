// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstdint>

#include <windows.h>
#include <unknwn.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <winrt/base.h>
#include <winrt/Windows.UI.Core.h>

// A first DirectX 12 picture for the UWP app (XBOX_PORT.md phase 2, step 1): the whole screen in
// one colour that tells how far the emulator got, until the D3D12 renderer draws the game.
//   blue, pulsing   the app runs, the game has not finished a frame yet
//   changing hues   the game is finishing frames (one hue step per flip)
//   orange          no game was found (see LocalState\shadps4-uwp.txt)
//   red             the emulator thread stopped (see LocalState\shadps4-uwp.txt)
namespace Uwp {

class StatusScreen {
public:
    /// Creates the device and the swap chain for the window; false (and a log line) on failure.
    bool Init(const winrt::Windows::UI::Core::CoreWindow& window);

    /// Clears the screen to the status colour and presents it (waits for the display's vsync).
    /// After a device error it logs once and does nothing more.
    void Draw();

    /// Waits for the GPU to finish before the app closes.
    void Shutdown();

private:
    static constexpr std::uint32_t BufferCount = 2;

    void WaitForBuffer(std::uint32_t index);
    void Fail(const char* what, HRESULT hr);

    winrt::com_ptr<ID3D12Device> device;
    winrt::com_ptr<ID3D12CommandQueue> queue;
    winrt::com_ptr<IDXGISwapChain3> swap_chain;
    winrt::com_ptr<ID3D12DescriptorHeap> rtv_heap;
    std::array<winrt::com_ptr<ID3D12Resource>, BufferCount> buffers;
    std::array<winrt::com_ptr<ID3D12CommandAllocator>, BufferCount> allocators;
    winrt::com_ptr<ID3D12GraphicsCommandList> list;
    winrt::com_ptr<ID3D12Fence> fence;
    std::array<std::uint64_t, BufferCount> fence_values{};
    std::uint64_t fence_counter = 0;
    HANDLE fence_event = nullptr;
    std::uint32_t rtv_size = 0;
    bool ready = false;
};

} // namespace Uwp
