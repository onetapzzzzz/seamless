#pragma once
#include <d3d11.h>
#include <dwmapi.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
namespace capture = ABI::Windows::Graphics::Capture;
namespace dx = ABI::Windows::Graphics::DirectX;
using ABI::Windows::Graphics::SizeInt32;

static int encode(Gdiplus::Bitmap &image, int w, int h, uint8_t *jpeg, int cap);
template <class T> static HRESULT factory(const wchar_t *name, ComPtr<T> &result) {
    HSTRING id = nullptr;
    HRESULT hr = WindowsCreateString(name, (UINT32)wcslen(name), &id);
    if (SUCCEEDED(hr))
        hr = RoGetActivationFactory(id, IID_PPV_ARGS(result.GetAddressOf()));
    WindowsDeleteString(id);
    return hr;
}
template <class T> static void closeCapture(ComPtr<T> &obj) {
    ComPtr<ABI::Windows::Foundation::IClosable> close;
    if (obj && SUCCEEDED(obj.As(&close)))
        close->Close();
    obj.Reset();
}

// Capture the HWND's compositor surface even when another window covers it.
// Crop off non-client chrome so the transmitted pointer and image use the same coordinates.
struct WindowFrames {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<dx::Direct3D11::IDirect3DDevice> winrtDevice;
    ComPtr<capture::IDirect3D11CaptureFramePool> pool;
    ComPtr<capture::IGraphicsCaptureSession> session;
    ComPtr<ID3D11Texture2D> staging;
    SizeInt32 size{};
    bool initialized = false;
    const dx::DirectXPixelFormat format = dx::DirectXPixelFormat_B8G8R8A8UIntNormalized;
    bool start(HWND win) {
        initialized = SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED));
        if (!initialized)
            return false;
        ComPtr<IGraphicsCaptureItemInterop> interop;
        ComPtr<capture::IGraphicsCaptureItem> item;
        ComPtr<capture::IDirect3D11CaptureFramePoolStatics2> frames;
        ComPtr<IDXGIDevice> adapter;
        ComPtr<IInspectable> d;
        return SUCCEEDED(factory(L"Windows.Graphics.Capture.GraphicsCaptureItem", interop)) &&
               SUCCEEDED(interop->CreateForWindow(win, IID_PPV_ARGS(item.GetAddressOf()))) &&
               SUCCEEDED(item->get_Size(&size)) && size.Width > 0 && size.Height > 0 &&
               size.Width <= 8192 && size.Height <= 8192 &&
               SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                           D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                           D3D11_SDK_VERSION, device.GetAddressOf(), nullptr,
                                           context.GetAddressOf())) &&
               SUCCEEDED(device.As(&adapter)) &&
               SUCCEEDED(CreateDirect3D11DeviceFromDXGIDevice(adapter.Get(), d.GetAddressOf())) &&
               SUCCEEDED(d.As(&winrtDevice)) &&
               SUCCEEDED(factory(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", frames)) &&
               SUCCEEDED(frames->CreateFreeThreaded(winrtDevice.Get(), format, 2, size,
                                                    pool.GetAddressOf())) &&
               SUCCEEDED(pool->CreateCaptureSession(item.Get(), session.GetAddressOf())) &&
               SUCCEEDED(session->StartCapture());
    }
    void stop() {
        closeCapture(session);
        closeCapture(pool);
        staging.Reset();
        winrtDevice.Reset();
        context.Reset();
        device.Reset();
        if (initialized) {
            RoUninitialize();
            initialized = false;
        }
    }
    int read(HWND win, uint8_t *jpeg, int cap) {
        ComPtr<capture::IDirect3D11CaptureFrame> frame;
        if (FAILED(pool->TryGetNextFrame(frame.GetAddressOf())))
            return -1;
        if (!frame)
            return 0;
        SizeInt32 current{};
        if (FAILED(frame->get_ContentSize(&current)))
            return -1;
        if (current.Width != size.Width || current.Height != size.Height) {
            if (current.Width <= 0 || current.Height <= 0)
                return 0;
            if (current.Width > 8192 || current.Height > 8192)
                return -1;
            closeCapture(frame);
            size = current;
            staging.Reset();
            return FAILED(pool->Recreate(winrtDevice.Get(), format, 2, size)) ? -1 : 0;
        }
        ComPtr<dx::Direct3D11::IDirect3DSurface> surface;
        ComPtr<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess> access;
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(frame->get_Surface(surface.GetAddressOf())) || FAILED(surface.As(&access)) ||
            FAILED(access->GetInterface(IID_PPV_ARGS(texture.GetAddressOf()))))
            return -1;
        D3D11_TEXTURE2D_DESC desc = {};
        texture->GetDesc(&desc);
        if (!staging) {
            desc.BindFlags = 0;
            desc.MiscFlags = 0;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, staging.GetAddressOf())))
                return -1;
        }
        RECT bounds = {}, client = {};
        POINT origin = {};
        if (FAILED(
                DwmGetWindowAttribute(win, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) ||
            !GetClientRect(win, &client) || !ClientToScreen(win, &origin))
            return 0;
        int x = (int)fmax(0, origin.x - bounds.left), y = (int)fmax(0, origin.y - bounds.top);
        int w = (int)fmin(client.right, (int)desc.Width - x),
            h = (int)fmin(client.bottom, (int)desc.Height - y);
        if (w <= 0 || h <= 0)
            return 0;
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE map = {};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)))
            return -1;
        int bytes;
        {
            Gdiplus::Bitmap image(w, h, map.RowPitch, PixelFormat32bppRGB,
                                  (BYTE *)map.pData + y * map.RowPitch + 4 * x);
            bytes = encode(image, w, h, jpeg, cap);
        }
        context->Unmap(staging.Get(), 0);
        return bytes;
    }
};
