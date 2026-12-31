// Захват одного окна через Windows.Graphics.Capture. В MSYS2-сборке GStreamer
// у d3d11screencapturesrc нет WGC, поэтому захват живёт в отдельном процессе:
// appsrc -> d3d11ipcsink, клиент принимает кадры через d3d11ipcsrc.
// Запуск: GrogarWgcHelper.exe <hwnd> <pipe-name> <parent-pid>.
// Готовность к приёму — строка "READY" в stdout; ошибки — в stderr.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <roapi.h>
#include <winstring.h>
#include <wrl/client.h>

// libuuid.a не содержит GUID параметризованных WinRT-интерфейсов
// (ITypedEventHandler<...>): initguid.h заставляет DEFINE_GUID определить их здесь.
#include <initguid.h>
#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/d3d11/gstd3d11.h>

#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace WG = ABI::Windows::Graphics;
namespace WGC = ABI::Windows::Graphics::Capture;
namespace WGDX = ABI::Windows::Graphics::DirectX::Direct3D11;
namespace WGD = ABI::Windows::Graphics::DirectX;
namespace WF = ABI::Windows::Foundation;
using Microsoft::WRL::ComPtr;

namespace {

constexpr INT32 kFramePoolBuffers = 4;
constexpr auto kPixelFormat = WGD::DirectXPixelFormat_B8G8R8A8UIntNormalized;

// HString из mingw-w64 WRL без конструктора от строки: обходимся Win32 HSTRING API.
struct HStr
{
    HSTRING handle = nullptr;
    explicit HStr(const wchar_t *text)
    {
        WindowsCreateString(text, static_cast<UINT32>(wcslen(text)), &handle);
    }
    ~HStr() { WindowsDeleteString(handle); }
    operator HSTRING() const { return handle; }
};

struct Capture
{
    GMainLoop *loop = nullptr;
    GstElement *pipeline = nullptr;
    GstElement *appsrc = nullptr;
    GstD3D11Device *device = nullptr;
    GstD3D11PoolAllocator *pool = nullptr;
    ComPtr<WGDX::IDirect3DDevice> winrtDevice;
    ComPtr<WGC::IGraphicsCaptureItem> item;
    ComPtr<WGC::IDirect3D11CaptureFramePool> framePool;
    ComPtr<WGC::IGraphicsCaptureSession> session;
    EventRegistrationToken frameToken{};
    INT32 width = 0;
    INT32 height = 0;
    DWORD parentPid = 0;
    HANDLE stopEvent = nullptr;
    int exitCode = 0;
    // B46: READY печатаем только после первого кадра (см. onFirstFrame/emitReady).
    // Поля читаются/пишутся только из главного цикла — отдельный лок не нужен.
    bool ready = false;
    guint readyTimeoutId = 0;
    // Free-threaded пул вызывает FrameArrived из нескольких потоков сразу.
    std::mutex mutex;
};

void closeInspectable(IInspectable *object)
{
    ComPtr<WF::IClosable> closable;
    if (object && SUCCEEDED(object->QueryInterface(IID_PPV_ARGS(&closable))))
        closable->Close();
}

// Текстуры GStreamer под размер кадра + caps appsrc. Старый пул освобождается,
// кадры в полёте держат ссылки на его памяти и доживают спокойно.
bool configureOutput(Capture &capture, INT32 width, INT32 height)
{
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;

    GstD3D11PoolAllocator *pool = gst_d3d11_pool_allocator_new(capture.device, &desc);
    if (!pool)
        return false;
    if (!gst_d3d11_allocator_set_active(GST_D3D11_ALLOCATOR(pool), TRUE)) {
        gst_object_unref(pool);
        return false;
    }
    if (capture.pool) {
        gst_d3d11_allocator_set_active(GST_D3D11_ALLOCATOR(capture.pool), FALSE);
        gst_object_unref(capture.pool);
    }
    capture.pool = pool;

    GstCaps *caps = gst_caps_new_simple("video/x-raw",
                                      "format", G_TYPE_STRING, "BGRA",
                                      "width", G_TYPE_INT, width,
                                      "height", G_TYPE_INT, height,
                                      "framerate", GST_TYPE_FRACTION, 0, 1,
                                      nullptr);
    // Имя структуры с "(memory:...)" gst_structure_validate_name отвергает:
    // caps feature задаётся отдельно.
    gst_caps_set_features(caps, 0,
                          gst_caps_features_new(GST_CAPS_FEATURE_MEMORY_D3D11_MEMORY, nullptr));
    gst_app_src_set_caps(GST_APP_SRC(capture.appsrc), caps);
    gst_caps_unref(caps);

    capture.width = width;
    capture.height = height;
    return true;
}

void pushFrame(Capture &capture, WGC::IDirect3D11CaptureFrame *frame)
{
    ComPtr<WGDX::IDirect3DSurface> surface;
    if (FAILED(frame->get_Surface(&surface)))
        return;
    ComPtr<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess> access;
    if (FAILED(surface.As(&access)))
        return;
    ComPtr<ID3D11Texture2D> texture;
    if (FAILED(access->GetInterface(IID_PPV_ARGS(&texture))))
        return;

    D3D11_TEXTURE2D_DESC texDesc{};
    texture->GetDesc(&texDesc);

    WG::SizeInt32 content{};
    if (FAILED(frame->get_ContentSize(&content)))
        return;
    if (content.Width != static_cast<INT32>(texDesc.Width)
        || content.Height != static_cast<INT32>(texDesc.Height)) {
        // Окно изменило размер, а пул кадров ещё нет: пересоздаём пул под новый
        // размер и пропускаем кадр — следующий придёт уже с новой текстурой.
        capture.framePool->Recreate(capture.winrtDevice.Get(), kPixelFormat,
                                    kFramePoolBuffers, content);
        return;
    }

    if (static_cast<INT32>(texDesc.Width) != capture.width
        || static_cast<INT32>(texDesc.Height) != capture.height) {
        if (!configureOutput(capture, static_cast<INT32>(texDesc.Width),
                             static_cast<INT32>(texDesc.Height)))
            return;
    }

    GstMemory *memory = nullptr;
    if (gst_d3d11_pool_allocator_acquire_memory(capture.pool, &memory) != GST_FLOW_OK || !memory)
        return;

    // Копия GPU -> GPU: текстура кадра сразу возвращается пулу WGC,
    // копия через CPU не нужна.
    ID3D11Resource *dst =
        gst_d3d11_memory_get_resource_handle(GST_D3D11_MEMORY_CAST(memory));
    ID3D11DeviceContext *context = gst_d3d11_device_get_device_context_handle(capture.device);
    gst_d3d11_device_lock(capture.device);
    context->CopyResource(dst, texture.Get());
    gst_d3d11_device_unlock(capture.device);

    GstBuffer *buffer = gst_buffer_new();
    gst_buffer_append_memory(buffer, memory);
    gst_app_src_push_buffer(GST_APP_SRC(capture.appsrc), buffer);
}

// WRL в mingw-w64 без event.h: обработчик FrameArrived — обычный COM-класс.
class FrameArrivedHandler
    : public WF::ITypedEventHandler<WGC::Direct3D11CaptureFramePool *, IInspectable *>
{
public:
    explicit FrameArrivedHandler(Capture *capture) : capture_(capture) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **object) override
    {
        if (riid == IID_IUnknown || riid == IID_IAgileObject
            || riid == IID___FITypedEventHandler_2_Windows__CGraphics__CCapture__CDirect3D11CaptureFramePool_IInspectable) {
            *object = static_cast<WF::ITypedEventHandler<WGC::Direct3D11CaptureFramePool *,
                                                         IInspectable *> *>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return static_cast<ULONG>(InterlockedIncrement(&refs_));
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG refs = static_cast<ULONG>(InterlockedDecrement(&refs_));
        if (refs == 0)
            delete this;
        return refs;
    }

    HRESULT STDMETHODCALLTYPE Invoke(WGC::IDirect3D11CaptureFramePool *sender,
                                     IInspectable *) override
    {
        std::lock_guard lock(capture_->mutex);
        for (;;) {
            ComPtr<WGC::IDirect3D11CaptureFrame> frame;
            if (FAILED(sender->TryGetNextFrame(&frame)) || !frame)
                break;
            pushFrame(*capture_, frame.Get());
        }
        return S_OK;
    }

private:
    Capture *capture_;
    volatile LONG refs_ = 1;
};

// B46: d3d11ipcsink создаёт IPC-сервер и отдаёт caps только после первого
// кадра. Если напечатать READY раньше (сразу после PLAYING), клиент начнёт
// negotiation без caps от сервера и зафиксирует заглушку 320x240. Поэтому
// READY печатаем лишь когда первый буфер дошёл до sink-пада.
gboolean emitReady(gpointer user)
{
    auto &capture = *static_cast<Capture *>(user);
    if (capture.ready)
        return G_SOURCE_REMOVE;
    capture.ready = true;
    if (capture.readyTimeoutId) {
        g_source_remove(capture.readyTimeoutId);
        capture.readyTimeoutId = 0;
    }
    std::printf("READY\n");
    std::fflush(stdout);
    return G_SOURCE_REMOVE;
}

// Окно может не отдавать кадры (например, свёрнуто). Без таймаута клиент
// навсегда остался бы в «Запуск захвата окна…».
gboolean readyTimeout(gpointer user)
{
    auto &capture = *static_cast<Capture *>(user);
    capture.readyTimeoutId = 0;
    if (capture.ready)
        return G_SOURCE_REMOVE;
    std::fprintf(stderr, "Окно не отдаёт кадры (возможно, свёрнуто)\n");
    capture.exitCode = 1;
    g_main_loop_quit(capture.loop);
    return G_SOURCE_REMOVE;
}

// Первый буфер на sink-паде: планируем READY в главном цикле и снимаем probe.
GstPadProbeReturn onFirstFrame(GstPad *, GstPadProbeInfo *, gpointer user)
{
    g_main_context_invoke(nullptr, emitReady, user);
    return GST_PAD_PROBE_REMOVE;
}

bool startCapture(Capture &capture, HWND window, const char *pipeName)
{
    ComPtr<WGC::IGraphicsCaptureSessionStatics> sessionStatics;
    HRESULT hr = RoGetActivationFactory(
        HStr(RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureSession),
        IID_PPV_ARGS(&sessionStatics));
    if (FAILED(hr)) {
        std::fprintf(stderr, "GraphicsCaptureSession недоступен: 0x%08lx\n", hr);
        return false;
    }
    boolean supported = FALSE;
    sessionStatics->IsSupported(&supported);
    if (!supported) {
        std::fprintf(stderr,
                     "Windows Graphics Capture не поддерживается (нужна Windows 10 1803+)\n");
        return false;
    }

    // Устройство D3D11 создаёт GStreamer, его же отдаём WGC: тогда текстуры
    // кадров и текстуры GStreamer живут на одном устройстве.
    capture.device = gst_d3d11_device_new(0, 0);
    if (!capture.device) {
        std::fprintf(stderr, "Не удалось создать устройство D3D11\n");
        return false;
    }
    ComPtr<ID3D11Device> d3d(gst_d3d11_device_get_device_handle(capture.device));
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IInspectable> graphicsDevice;
    if (FAILED(d3d.As(&dxgi))
        || FAILED(CreateDirect3D11DeviceFromDXGIDevice(dxgi.Get(), &graphicsDevice))
        || FAILED(graphicsDevice.As(&capture.winrtDevice))) {
        std::fprintf(stderr, "Не удалось связать D3D11 с WinRT\n");
        return false;
    }

    ComPtr<IGraphicsCaptureItemInterop> interop;
    hr = RoGetActivationFactory(HStr(RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureItem),
                                IID_PPV_ARGS(&interop));
    if (FAILED(hr)) {
        std::fprintf(stderr, "GraphicsCaptureItem недоступен: 0x%08lx\n", hr);
        return false;
    }
    hr = interop->CreateForWindow(window, IID_PPV_ARGS(&capture.item));
    if (FAILED(hr)) {
        std::fprintf(stderr, "CreateForWindow: 0x%08lx\n", hr);
        return false;
    }

    WG::SizeInt32 size{};
    capture.item->get_Size(&size);
    if (size.Width <= 0 || size.Height <= 0) {
        std::fprintf(stderr, "Окно имеет нулевой размер\n");
        return false;
    }

    ComPtr<WGC::IDirect3D11CaptureFramePoolStatics2> poolStatics;
    hr = RoGetActivationFactory(
        HStr(RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFramePool),
        IID_PPV_ARGS(&poolStatics));
    if (FAILED(hr)) {
        std::fprintf(stderr, "Direct3D11CaptureFramePool недоступен: 0x%08lx\n", hr);
        return false;
    }
    hr = poolStatics->CreateFreeThreaded(capture.winrtDevice.Get(), kPixelFormat,
                                         kFramePoolBuffers, size, &capture.framePool);
    if (FAILED(hr)) {
        std::fprintf(stderr, "CreateFreeThreaded: 0x%08lx\n", hr);
        return false;
    }

    capture.appsrc = gst_element_factory_make("appsrc", nullptr);
    GstElement *sink = gst_element_factory_make("d3d11ipcsink", nullptr);
    if (!capture.appsrc || !sink) {
        std::fprintf(stderr, "Не удалось создать appsrc / d3d11ipcsink\n");
        if (sink)
            gst_object_unref(sink);
        return false;
    }
    g_object_set(capture.appsrc,
                 "is-live", TRUE,
                 "format", GST_FORMAT_TIME,
                 "do-timestamp", TRUE,
                 "max-buffers", static_cast<guint64>(kFramePoolBuffers),
                 "leaky-type", 2,
                 nullptr);
    g_object_set(sink,
                 "pipe-name", pipeName,
                 "adapter", 0,
                 "sync", FALSE,
                 nullptr);

    capture.pipeline = gst_pipeline_new("grogar-wgc");
    gst_bin_add_many(GST_BIN(capture.pipeline), capture.appsrc, sink, nullptr);
    if (!gst_element_link(capture.appsrc, sink)) {
        std::fprintf(stderr, "Не согласовали appsrc -> d3d11ipcsink\n");
        return false;
    }

    // B46: READY — по первому кадру на sink-паде, а не сразу после PLAYING.
    if (GstPad *sinkPad = gst_element_get_static_pad(sink, "sink")) {
        gst_pad_add_probe(sinkPad, GST_PAD_PROBE_TYPE_BUFFER, onFirstFrame,
                          &capture, nullptr);
        gst_object_unref(sinkPad);
    }

    if (!configureOutput(capture, size.Width, size.Height)) {
        std::fprintf(stderr, "Не удалось создать пул текстур GStreamer\n");
        return false;
    }

    auto *handler = new FrameArrivedHandler(&capture);
    hr = capture.framePool->add_FrameArrived(handler, &capture.frameToken);
    handler->Release();
    if (FAILED(hr)) {
        std::fprintf(stderr, "add_FrameArrived: 0x%08lx\n", hr);
        return false;
    }

    hr = capture.framePool->CreateCaptureSession(capture.item.Get(), &capture.session);
    if (FAILED(hr)) {
        std::fprintf(stderr, "CreateCaptureSession: 0x%08lx\n", hr);
        return false;
    }
    capture.session->StartCapture();
    return true;
}

gboolean onBusMessage(GstBus *, GstMessage *message, gpointer user)
{
    auto &capture = *static_cast<Capture *>(user);
    switch (GST_MESSAGE_TYPE(message)) {
    case GST_MESSAGE_ERROR: {
        GError *error = nullptr;
        gchar *debug = nullptr;
        gst_message_parse_error(message, &error, &debug);
        std::fprintf(stderr, "%s\n", error ? error->message : "неизвестная ошибка пайплайна");
        g_clear_error(&error);
        g_free(debug);
        capture.exitCode = 1;
        g_main_loop_quit(capture.loop);
        break;
    }
    case GST_MESSAGE_EOS:
        g_main_loop_quit(capture.loop);
        break;
    default:
        break;
    }
    return TRUE;
}

DWORD WINAPI watchParent(LPVOID user)
{
    auto &capture = *static_cast<Capture *>(user);
    HANDLE parent = OpenProcess(SYNCHRONIZE, FALSE, capture.parentPid);
    if (!parent) {
        g_main_loop_quit(capture.loop);
        return 0;
    }
    // Выходим и при смерти клиента, и при штатной остановке самого хелпера.
    HANDLE handles[] = { parent, capture.stopEvent };
    WaitForMultipleObjects(2, handles, FALSE, INFINITE);
    CloseHandle(parent);
    g_main_loop_quit(capture.loop);
    return 0;
}

} // namespace

int main(int argc, char *argv[])
{
    if (argc != 4) {
        std::fprintf(stderr, "usage: GrogarWgcHelper <hwnd> <pipe-name> <parent-pid>\n");
        return 2;
    }
    const auto window = reinterpret_cast<HWND>(
        static_cast<UINT_PTR>(std::strtoull(argv[1], nullptr, 10)));
    const char *pipeName = argv[2];

    gst_init(&argc, &argv);
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) {
        std::fprintf(stderr, "RoInitialize не удался\n");
        return 1;
    }

    Capture capture;
    capture.parentPid = static_cast<DWORD>(std::strtoul(argv[3], nullptr, 10));
    capture.stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    capture.loop = g_main_loop_new(nullptr, FALSE);

    if (!IsWindow(window)) {
        std::fprintf(stderr, "Окно не существует\n");
        return 1;
    }
    if (!startCapture(capture, window, pipeName))
        return 1;

    GstBus *bus = gst_element_get_bus(capture.pipeline);
    gst_bus_add_watch(bus, onBusMessage, &capture);
    gst_object_unref(bus);

    HANDLE watchdog = CreateThread(nullptr, 0, watchParent, &capture, 0, nullptr);

    // B46: READY печатает emitReady по первому кадру; если кадров нет — таймаут.
    capture.readyTimeoutId = g_timeout_add_seconds(5, readyTimeout, &capture);

    if (gst_element_set_state(capture.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        std::fprintf(stderr, "Не удалось запустить пайплайн захвата\n");
        return 1;
    }

    g_main_loop_run(capture.loop);

    {
        std::lock_guard lock(capture.mutex);
        closeInspectable(static_cast<IInspectable *>(capture.session.Get()));
        if (capture.framePool) {
            capture.framePool->remove_FrameArrived(capture.frameToken);
            closeInspectable(static_cast<IInspectable *>(capture.framePool.Get()));
        }
        gst_element_set_state(capture.pipeline, GST_STATE_NULL);
        gst_object_unref(capture.pipeline);
        if (capture.pool) {
            gst_d3d11_allocator_set_active(GST_D3D11_ALLOCATOR(capture.pool), FALSE);
            gst_object_unref(capture.pool);
        }
        gst_object_unref(capture.device);
    }

    SetEvent(capture.stopEvent);
    if (watchdog) {
        WaitForSingleObject(watchdog, INFINITE);
        CloseHandle(watchdog);
    }
    CloseHandle(capture.stopEvent);
    g_main_loop_unref(capture.loop);
    RoUninitialize();
    return capture.exitCode;
}
