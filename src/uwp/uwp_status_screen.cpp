// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "uwp/uwp_status_screen.h"

#include <atomic>
#include <chrono>
#include <cmath>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Display.h>

#include <fmt/format.h>

#include "uwp/uwp_host.h"

namespace Uwp {

namespace {

std::atomic<int> g_status{static_cast<int>(AppStatus::Starting)};
std::atomic<std::uint64_t> g_flips{0};

struct Color {
    float r, g, b;
};

// hue in [0, 1), full value and the given saturation.
Color FromHue(float hue, float saturation, float value) {
    const float h = hue * 6.0f;
    const int sector = static_cast<int>(h) % 6;
    const float f = h - std::floor(h);
    const float p = value * (1.0f - saturation);
    const float q = value * (1.0f - saturation * f);
    const float t = value * (1.0f - saturation * (1.0f - f));
    switch (sector) {
    case 0:
        return {value, t, p};
    case 1:
        return {q, value, p};
    case 2:
        return {p, value, t};
    case 3:
        return {p, q, value};
    case 4:
        return {t, p, value};
    default:
        return {value, p, q};
    }
}

Color StatusColor() {
    switch (static_cast<AppStatus>(g_status.load(std::memory_order_relaxed))) {
    case AppStatus::NoGame:
        return {0.70f, 0.35f, 0.0f};
    case AppStatus::Stopped:
        return {0.65f, 0.05f, 0.05f};
    case AppStatus::Starting:
        break;
    }
    const std::uint64_t flips = g_flips.load(std::memory_order_relaxed);
    if (flips == 0) {
        using namespace std::chrono;
        const double seconds =
            duration<double>(steady_clock::now().time_since_epoch()).count();
        const float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(seconds * 2.0));
        return {0.02f, 0.06f + 0.06f * pulse, 0.25f + 0.25f * pulse};
    }
    return FromHue(static_cast<float>(flips % 120) / 120.0f, 0.65f, 0.55f);
}

} // namespace

void SetStatus(AppStatus status) {
    g_status.store(static_cast<int>(status), std::memory_order_relaxed);
}

void OnGuestFlip() {
    g_flips.fetch_add(1, std::memory_order_relaxed);
}

void StatusScreen::Fail(const char* what, HRESULT hr) {
    AppLog(fmt::format("Status screen: {} failed ({:#010x}); the screen stays empty", what,
                       static_cast<std::uint32_t>(hr)));
    ready = false;
}

bool StatusScreen::Init(const winrt::Windows::UI::Core::CoreWindow& window) {
    HRESULT hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(device.put()));
    if (FAILED(hr)) {
        Fail("D3D12CreateDevice", hr);
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    hr = device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(queue.put()));
    if (FAILED(hr)) {
        Fail("CreateCommandQueue", hr);
        return false;
    }

    winrt::com_ptr<IDXGIFactory4> factory;
    hr = CreateDXGIFactory2(0, IID_PPV_ARGS(factory.put()));
    if (FAILED(hr)) {
        Fail("CreateDXGIFactory2", hr);
        return false;
    }

    // The window's size in pixels (its bounds are in device-independent units).
    float dpi = 96.0f;
    try {
        dpi = winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView().LogicalDpi();
    } catch (const winrt::hresult_error&) {
    }
    const auto bounds = window.Bounds();
    std::uint32_t width = static_cast<std::uint32_t>(std::lround(bounds.Width * dpi / 96.0f));
    std::uint32_t height = static_cast<std::uint32_t>(std::lround(bounds.Height * dpi / 96.0f));
    if (width == 0 || height == 0) {
        width = 1920;
        height = 1080;
    }

    DXGI_SWAP_CHAIN_DESC1 swap_desc{};
    swap_desc.Width = width;
    swap_desc.Height = height;
    swap_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    swap_desc.SampleDesc.Count = 1;
    swap_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swap_desc.BufferCount = BufferCount;
    swap_desc.Scaling = DXGI_SCALING_STRETCH;
    swap_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    swap_desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    winrt::com_ptr<IDXGISwapChain1> swap_chain1;
    hr = factory->CreateSwapChainForCoreWindow(queue.get(), winrt::get_unknown(window), &swap_desc,
                                               nullptr, swap_chain1.put());
    if (FAILED(hr)) {
        Fail("CreateSwapChainForCoreWindow", hr);
        return false;
    }
    swap_chain = swap_chain1.try_as<IDXGISwapChain3>();
    if (!swap_chain) {
        Fail("IDXGISwapChain3", E_NOINTERFACE);
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap_desc.NumDescriptors = BufferCount;
    hr = device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(rtv_heap.put()));
    if (FAILED(hr)) {
        Fail("CreateDescriptorHeap", hr);
        return false;
    }
    rtv_size = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_CPU_DESCRIPTOR_HANDLE handle = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    for (std::uint32_t i = 0; i < BufferCount; ++i) {
        hr = swap_chain->GetBuffer(i, IID_PPV_ARGS(buffers[i].put()));
        if (FAILED(hr)) {
            Fail("GetBuffer", hr);
            return false;
        }
        device->CreateRenderTargetView(buffers[i].get(), nullptr, handle);
        handle.ptr += rtv_size;

        hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                            IID_PPV_ARGS(allocators[i].put()));
        if (FAILED(hr)) {
            Fail("CreateCommandAllocator", hr);
            return false;
        }
    }

    hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].get(), nullptr,
                                   IID_PPV_ARGS(list.put()));
    if (FAILED(hr)) {
        Fail("CreateCommandList", hr);
        return false;
    }
    list->Close();

    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.put()));
    if (FAILED(hr)) {
        Fail("CreateFence", hr);
        return false;
    }
    fence_event = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS);
    if (!fence_event) {
        Fail("CreateEventExW", HRESULT_FROM_WIN32(GetLastError()));
        return false;
    }

    AppLog(fmt::format("Status screen: DirectX 12 ready, {}x{}", width, height));
    ready = true;
    return true;
}

void StatusScreen::WaitForBuffer(std::uint32_t index) {
    if (fence->GetCompletedValue() < fence_values[index]) {
        fence->SetEventOnCompletion(fence_values[index], fence_event);
        WaitForSingleObjectEx(fence_event, INFINITE, FALSE);
    }
}

void StatusScreen::Draw() {
    if (!ready) {
        return;
    }
    const std::uint32_t index = swap_chain->GetCurrentBackBufferIndex();
    WaitForBuffer(index);

    allocators[index]->Reset();
    list->Reset(allocators[index].get(), nullptr);

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = buffers[index].get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    list->ResourceBarrier(1, &barrier);

    D3D12_CPU_DESCRIPTOR_HANDLE handle = rtv_heap->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<SIZE_T>(index) * rtv_size;
    const Color color = StatusColor();
    const float clear[4] = {color.r, color.g, color.b, 1.0f};
    list->ClearRenderTargetView(handle, clear, 0, nullptr);

    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    list->ResourceBarrier(1, &barrier);
    list->Close();

    ID3D12CommandList* lists[] = {list.get()};
    queue->ExecuteCommandLists(1, lists);

    const HRESULT hr = swap_chain->Present(1, 0);
    if (FAILED(hr)) {
        Fail("Present", hr);
        return;
    }
    fence_values[index] = ++fence_counter;
    queue->Signal(fence.get(), fence_counter);
}

void StatusScreen::Shutdown() {
    if (queue && fence && fence_event) {
        ++fence_counter;
        queue->Signal(fence.get(), fence_counter);
        if (fence->GetCompletedValue() < fence_counter) {
            fence->SetEventOnCompletion(fence_counter, fence_event);
            WaitForSingleObjectEx(fence_event, 2000, FALSE);
        }
    }
    if (fence_event) {
        CloseHandle(fence_event);
        fence_event = nullptr;
    }
    ready = false;
}

} // namespace Uwp
