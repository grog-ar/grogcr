#include "VideoPipeline.h"
#include "SignalingClient.h"
#include "VideoSourceModel.h"

#include <QDebug>
#include <QMetaObject>
#include <QMutexLocker>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>
#include <gst/webrtc/webrtc.h>
#include <span>

#ifdef Q_OS_WIN
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QUuid>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#ifdef GROGAR_HAVE_PORTAL
#include <unistd.h>
#endif

#ifdef GROGAR_HAVE_X11
#include "X11Capture.h"

#include <QGuiApplication>
#include <QScreen>
#endif

namespace {

#ifdef Q_OS_WIN
constexpr const char *kSinkFactory = "qml6d3d11sink";
#else
constexpr const char *kSinkFactory = "qml6glsink";
#endif

enum class Codec { H264, HEVC, AV1 };

const char *codecLabel(Codec codec)
{
    switch (codec) {
    case Codec::H264: return "H.264";
    case Codec::HEVC: return "HEVC";
    case Codec::AV1:  return "AV1";
    }
    return "";
}

struct EncoderEntry {
    const char *factory;
    Codec codec;
    bool autoPick;
};

// Порядок = предпочтение: аппаратные AV1 → аппаратные HEVC → аппаратные H.264 → программный
// H.264. Программные HEVC/AV1 (autoPick = false) слишком тяжёлые для живого тракта и в
// автовыбор не входят, но доступны вручную.
#ifdef Q_OS_WIN
constexpr EncoderEntry kEncoders[] = {
    { "nvav1enc",         Codec::AV1,  true },
    { "qsvav1enc",        Codec::AV1,  true },
    { "amfav1enc",        Codec::AV1,  true },
    { "nvd3d11h265enc",   Codec::HEVC, true },
    { "nvautogpuh265enc", Codec::HEVC, true },
    { "mfh265enc",        Codec::HEVC, true },
    { "qsvh265enc",       Codec::HEVC, true },
    { "amfh265enc",       Codec::HEVC, true },
    { "nvd3d11h264enc",   Codec::H264, true },
    { "nvautogpuh264enc", Codec::H264, true },
    { "mfh264enc",        Codec::H264, true },
    { "qsvh264enc",       Codec::H264, true },
    { "amfh264enc",       Codec::H264, true },
    { "x264enc",          Codec::H264, true },
    { "openh264enc",      Codec::H264, true },
    { "x265enc",          Codec::HEVC, false },
    { "svtav1enc",        Codec::AV1,  false },
};
constexpr const char *kDecodersH264[] = { "d3d11h264dec", "qsvh264dec", "avdec_h264", "openh264dec" };
constexpr const char *kDecodersHEVC[] = { "d3d11h265dec", "qsvh265dec", "avdec_h265" };
constexpr const char *kDecodersAV1[]  = { "d3d11av1dec", "qsvav1dec", "avdec_av1", "dav1ddec" };
#else
constexpr EncoderEntry kEncoders[] = {
    { "vaav1enc",         Codec::AV1,  true },
    { "nvav1enc",         Codec::AV1,  true },
    { "qsvav1enc",        Codec::AV1,  true },
    { "vah265enc",        Codec::HEVC, true },
    { "nvautogpuh265enc", Codec::HEVC, true },
    { "nvh265enc",        Codec::HEVC, true },
    { "qsvh265enc",       Codec::HEVC, true },
    { "vah264enc",        Codec::H264, true },
    { "nvautogpuh264enc", Codec::H264, true },
    { "nvh264enc",        Codec::H264, true },
    { "qsvh264enc",       Codec::H264, true },
    { "x264enc",          Codec::H264, true },
    { "openh264enc",      Codec::H264, true },
    { "x265enc",          Codec::HEVC, false },
    { "svtav1enc",        Codec::AV1,  false },
};
constexpr const char *kDecodersH264[] = { "vah264dec", "nvh264dec", "qsvh264dec",
                                          "avdec_h264", "openh264dec" };
constexpr const char *kDecodersHEVC[] = { "vah265dec", "nvh265dec", "qsvh265dec", "avdec_h265" };
constexpr const char *kDecodersAV1[]  = { "vaav1dec", "qsvav1dec", "avdec_av1", "dav1ddec" };
#endif

std::span<const char *const> decodersFor(Codec codec)
{
    switch (codec) {
    case Codec::H264: return kDecodersH264;
    case Codec::HEVC: return kDecodersHEVC;
    case Codec::AV1:  return kDecodersAV1;
    }
    return {};
}

const char *parserFor(Codec codec)
{
    switch (codec) {
    case Codec::H264: return "h264parse";
    case Codec::HEVC: return "h265parse";
    case Codec::AV1:  return "av1parse";
    }
    return nullptr;
}

const char *payloaderFor(Codec codec)
{
    switch (codec) {
    case Codec::H264: return "rtph264pay";
    case Codec::HEVC: return "rtph265pay";
    case Codec::AV1:  return "rtpav1pay";
    }
    return nullptr;
}

const char *depayloadersFor(Codec codec)
{
    switch (codec) {
    case Codec::H264: return "rtph264depay";
    case Codec::HEVC: return "rtph265depay";
    case Codec::AV1:  return "rtpav1depay";
    }
    return nullptr;
}

bool codecFromEncodingName(const gchar *encoding, Codec &codec)
{
    if (g_ascii_strcasecmp(encoding, "H264") == 0) {
        codec = Codec::H264;
        return true;
    }
    if (g_ascii_strcasecmp(encoding, "H265") == 0) {
        codec = Codec::HEVC;
        return true;
    }
    if (g_ascii_strcasecmp(encoding, "AV1") == 0) {
        codec = Codec::AV1;
        return true;
    }
    return false;
}

// Элемент может быть зарегистрирован, но не работать без драйвера: переход в READY это отсекает.
GstElement *makeFirstAvailable(std::span<const char *const> factories, QString &chosen,
                               const QStringList &skip = {})
{
    for (const char *factory : factories) {
        if (skip.contains(QLatin1StringView(factory)))
            continue;
        GstElement *element = gst_element_factory_make(factory, nullptr);
        if (!element)
            continue;
        if (gst_element_set_state(element, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE) {
            chosen = QLatin1StringView(factory);
            return element;
        }
        gst_element_set_state(element, GST_STATE_NULL);
        gst_object_unref(element);
    }
    return nullptr;
}

bool encoderUsable(const char *factory)
{
    GstElement *element = gst_element_factory_make(factory, nullptr);
    if (!element)
        return false;
    const bool usable =
        gst_element_set_state(element, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE;
    gst_element_set_state(element, GST_STATE_NULL);
    gst_object_unref(element);
    return usable;
}

struct OfferCtx {
    VideoPipeline *pipeline;
    GstElement *webrtc; // владеет ссылкой
};

// Единицы bitrate у плагинов разные: kbit/s (x264/nv/va/qsv), bit/s (openh264/mf/amf).
// Определяем по описанию свойства; имя — bitrate либо target-bitrate (svtav1enc).
void applyBitrateKbps(GstElement *encoder, guint kbps)
{
    GObjectClass *klass = G_OBJECT_GET_CLASS(encoder);
    const char *name = g_object_class_find_property(klass, "bitrate") ? "bitrate" : "target-bitrate";
    GParamSpec *spec = g_object_class_find_property(klass, name);
    if (!spec)
        return;
    const QString blurb = QString::fromUtf8(g_param_spec_get_blurb(spec)).toLower();
    const bool perKilo = blurb.contains(QLatin1StringView("kbit"))
        || blurb.contains(QLatin1StringView("kbps"));
    g_object_set(encoder, name, perKilo ? kbps : kbps * 1000u, nullptr);
}

// C-15: сглаживание IDR-берстов NVENC. Порт VPS (100 Мбит/с) срезает хвост
// берста: потери идут подряд по 20–30 пакетов, ULPFEC (≤1 пакета на группу)
// их не закрывает. VBV-буфер ограничивает размер кадра: ~100 мс битрейта,
// кламп 100..400 kbit (≈12..50 КиБ). strict-gop сдерживает разброс GOP.
// vbv-buffer-size ставится только при поддержке устройством — guard как в
// applyBitrateKbps; оба свойства есть в 1.26 (потолок API соблюдён).
void applyNvencBurstCap(GstElement *encoder, guint kbps)
{
    GObjectClass *klass = G_OBJECT_GET_CLASS(encoder);
    if (g_object_class_find_property(klass, "strict-gop"))
        g_object_set(encoder, "strict-gop", TRUE, nullptr);
    if (g_object_class_find_property(klass, "vbv-buffer-size"))
        g_object_set(encoder, "vbv-buffer-size", qBound(100u, kbps / 10, 400u), nullptr);
}

// Эвристика автобитрейта: бит на пиксель кадра. 1080p30: H.264 ≈ 6.2 Мбит/с,
// HEVC ≈ 4.4 Мбит/с (прежний «рабочий» уровень), AV1 ≈ 3.7 Мбит/с.
// framerate 0/1 (WGC → MF) трактуем как 30 fps. Кламп 300..20000 kbit/s.
guint autoBitrateKbps(Codec codec, int width, int height, int fpsNum, int fpsDen)
{
    const double bpp = codec == Codec::H264 ? 0.10 : codec == Codec::HEVC ? 0.07 : 0.06;
    const double fps = fpsNum > 0 && fpsDen > 0 ? double(fpsNum) / fpsDen : 30.0;
    const double kbps = double(width) * height * fps * bpp / 1000.0;
    return static_cast<guint>(qBound(300.0, kbps, 20000.0));
}

struct BitrateProbeCtx {
    GstElement *encoder; // принадлежит bin, живёт дольше probe
    Codec codec;
    bool nvenc = false; // C-15: NVENC — ограничить IDR-берст после автобитрейта
};

// Probe на sink-паде кодировщика: срабатывает ДО обработчика CAPS (set_format),
// поэтому bitrate успевает примениться при инициализации кодировщика.
GstPadProbeReturn onEncoderCapsProbe(GstPad *, GstPadProbeInfo *info, gpointer userData)
{
    GstEvent *event = GST_PAD_PROBE_INFO_EVENT(info);
    if (GST_EVENT_TYPE(event) != GST_EVENT_CAPS)
        return GST_PAD_PROBE_OK;
    auto *ctx = static_cast<BitrateProbeCtx *>(userData);
    GstCaps *caps = nullptr;
    gst_event_parse_caps(event, &caps);
    const GstStructure *s = gst_caps_get_structure(caps, 0);
    int width = 0, height = 0, fpsNum = 0, fpsDen = 1;
    gst_structure_get_int(s, "width", &width);
    gst_structure_get_int(s, "height", &height);
    gst_structure_get_fraction(s, "framerate", &fpsNum, &fpsDen);
    if (width > 0 && height > 0) {
        const guint kbps = autoBitrateKbps(ctx->codec, width, height, fpsNum, fpsDen);
        applyBitrateKbps(ctx->encoder, kbps);
        if (ctx->nvenc)
            applyNvencBurstCap(ctx->encoder, kbps);
        qInfo() << "Автобитрейт:" << kbps << "kbit/s для" << width << "x" << height;
    }
    return GST_PAD_PROBE_REMOVE;
}

const char *iceConnectionStateName(GstWebRTCICEConnectionState state)
{
    switch (state) {
    case GST_WEBRTC_ICE_CONNECTION_STATE_NEW:          return "new";
    case GST_WEBRTC_ICE_CONNECTION_STATE_CHECKING:     return "checking";
    case GST_WEBRTC_ICE_CONNECTION_STATE_CONNECTED:    return "connected";
    case GST_WEBRTC_ICE_CONNECTION_STATE_COMPLETED:    return "completed";
    case GST_WEBRTC_ICE_CONNECTION_STATE_FAILED:       return "failed";
    case GST_WEBRTC_ICE_CONNECTION_STATE_DISCONNECTED: return "disconnected";
    case GST_WEBRTC_ICE_CONNECTION_STATE_CLOSED:       return "closed";
    }
    return "?";
}

const char *peerConnectionStateName(GstWebRTCPeerConnectionState state)
{
    switch (state) {
    case GST_WEBRTC_PEER_CONNECTION_STATE_NEW:          return "new";
    case GST_WEBRTC_PEER_CONNECTION_STATE_CONNECTING:   return "connecting";
    case GST_WEBRTC_PEER_CONNECTION_STATE_CONNECTED:    return "connected";
    case GST_WEBRTC_PEER_CONNECTION_STATE_DISCONNECTED: return "disconnected";
    case GST_WEBRTC_PEER_CONNECTION_STATE_FAILED:       return "failed";
    case GST_WEBRTC_PEER_CONNECTION_STATE_CLOSED:       return "closed";
    }
    return "?";
}

// notify приходит из потока webrtcbin; здесь только логирование, Qt-объекты не трогаем.
void onWebrtcStateNotify(GObject *webrtc, GParamSpec *, gpointer)
{
    auto ice = GST_WEBRTC_ICE_CONNECTION_STATE_NEW;
    auto pc = GST_WEBRTC_PEER_CONNECTION_STATE_NEW;
    g_object_get(webrtc, "ice-connection-state", &ice, "connection-state", &pc, nullptr);
    qInfo() << "Соединение: ICE =" << iceConnectionStateName(ice)
            << ", PeerConnection =" << peerConnectionStateName(pc);
}

} // namespace

VideoPipeline::VideoPipeline(VideoSourceModel *sources, QObject *parent)
    : QObject(parent), sources_(sources)
{
    // Создание элемента загружает плагин, а его G_DEFINE_TYPE регистрирует QML-тип
    // видеоповерхности. Это обязано произойти до загрузки QML-движком Main.qml.
    GstElement *probe = gst_element_factory_make(kSinkFactory, nullptr);
    if (probe) {
        gst_object_unref(probe);
    } else {
        setError(QStringLiteral("Элемент GStreamer %1 недоступен")
                     .arg(QLatin1StringView(kSinkFactory)));
    }

    encoderOptions_.append(QVariantMap{
        { QStringLiteral("id"), QStringLiteral("auto") },
        { QStringLiteral("label"), QStringLiteral("Авто — лучший аппаратный") },
    });
    for (const EncoderEntry &entry : kEncoders) {
        if (!encoderUsable(entry.factory))
            continue;
        encoderOptions_.append(QVariantMap{
            { QStringLiteral("id"), QLatin1StringView(entry.factory) },
            { QStringLiteral("label"),
              QStringLiteral("%1 · %2").arg(QLatin1StringView(entry.factory),
                                           QLatin1StringView(codecLabel(entry.codec))) },
        });
    }

	resolutionOptions_.append(QVariantMap{
		{ QStringLiteral("id"), QStringLiteral("auto") },
		{ QStringLiteral("label"), QStringLiteral("Авто — как у источника") },
	});
	// Размеры должны быть кратны 16 (требование VA-API и многих аппаратных энкодеров).
	// 854x480 и 640x360 не кратны 16, что вызывает отказ vah264enc/nvh264enc.
	const struct { const char *id; const char *label; } kResolutions[] = {
		{ "3840x2160", "2160p · 3840×2160" },
		{ "2560x1440", "1440p · 2560×1440" },
		{ "1920x1080", "1080p · 1920×1080" },
		{ "1280x720",  "720p · 1280×720" },
		{ "848x480",   "480p · 848×480" },
		{ "640x368",   "360p · 640×368" },
	};
	for (const auto &r : kResolutions)
		resolutionOptions_.append(QVariantMap{
			{ QStringLiteral("id"), QLatin1StringView(r.id) },
			{ QStringLiteral("label"), QString::fromUtf8(r.label) },
		});

    connect(&busTimer_, &QTimer::timeout, this, &VideoPipeline::pollBus);
    connectSignaling();

#ifdef GROGAR_HAVE_X11
    connect(&x11Timer_, &QTimer::timeout, this, &VideoPipeline::pollX11Window);
#endif

#ifdef Q_OS_WIN
    connect(&wgcWindowTimer_, &QTimer::timeout, this, &VideoPipeline::pollWgcWindow);
#endif

#ifdef GROGAR_HAVE_PORTAL
    portal_ = new ScreenCastPortal(this);

    connect(portal_, &ScreenCastPortal::ready, this, [this](quint32 nodeId, int fd) {
        setPending(false);
        portalFd_ = fd;
        portalNodeId_ = nodeId;
        startPortalSource(nodeId);
    });

    connect(portal_, &ScreenCastPortal::failed, this, [this](const QString &message) {
        setPending(false);
        setError(message);
    });

    connect(portal_, &ScreenCastPortal::cancelled, this, [this] {
        setPending(false);
    });
#endif
}

VideoPipeline::~VideoPipeline()
{
    teardown();
}

#ifdef GROGAR_HAVE_PORTAL
// Общий старт портал-источника: первый запуск и B11-рестарт сессии.
// Нода жива, пока открыт портал-сеанс; fd не перевыпрашиваем.
void VideoPipeline::startPortalSource(quint32 nodeId)
{
    GstElement *source = gst_element_factory_make("pipewiresrc", nullptr);
    if (!source) {
        setError(QStringLiteral("Элемент GStreamer pipewiresrc недоступен"));
        teardown();
        return;
    }
    // Свой дубликат держим до teardown: владение fd внутри pipewiresrc
    // зависит от версии PipeWire, закрывать его дважды нельзя.
    const QByteArray node = QByteArray::number(nodeId);
    const char *nodeProperty =
        g_object_class_find_property(G_OBJECT_GET_CLASS(source), "target-object")
            ? "target-object"
            : "path";
    g_object_set(source,
                 "fd", ::dup(portalFd_),
                 nodeProperty, node.constData(),
                 "do-timestamp", TRUE,
                 nullptr);
    startWithSource(source, pendingSourceName_);
}
#endif

void VideoPipeline::setVideoItem(QQuickItem *item)
{
    if (videoItem_ == item)
        return;
    // B22: sink хранит сырой указатель на прежнюю поверхность; QPointer videoItem_
    // обнулится сам, а указатель внутри sink — нет. Смена/исчезновение item при
    // живом тракте оставила бы его висеть. При штатном выходе порядок уже
    // гарантирован aboutToQuit (client/main.cpp), это защита остальных путей.
    if (pipeline_)
        teardown();
    videoItem_ = item;
    emit videoItemChanged();
}

void VideoPipeline::setError(const QString &text)
{
    if (error_ == text)
        return;
    error_ = text;
    emit errorChanged();
}

void VideoPipeline::setCurrentSource(const QString &text)
{
    if (currentSource_ == text)
        return;
    currentSource_ = text;
    emit currentSourceChanged();
}

void VideoPipeline::setPending(bool value)
{
    if (pending_ == value)
        return;
    pending_ = value;
    emit pendingChanged();
}

void VideoPipeline::setPendingMessage(const QString &text)
{
    if (pendingMessage_ == text)
        return;
    pendingMessage_ = text;
    emit pendingMessageChanged();
}

void VideoPipeline::setServerEnabled(bool value)
{
    if (serverEnabled_ == value)
        return;
    serverEnabled_ = value;
    emit serverEnabledChanged();

    // Состав звеньев меняется, поэтому пайплайн пересоздаётся целиком.
    if (active() && currentRow_ >= 0)
        select(currentRow_);
}

void VideoPipeline::setServerAddress(const QString &value)
{
    if (serverAddress_ == value)
        return;
    serverAddress_ = value;
    emit serverAddressChanged();

    // Новый адрес читается только при создании пайплайна — переподключаемся сразу.
    // В прямом предпросмотре адрес не используется, пересоздавать нечего.
    if (active() && serverEnabled_ && currentRow_ >= 0)
        select(currentRow_);
}

void VideoPipeline::setCodecChain(const QString &text)
{
    if (codecChain_ == text)
        return;
    codecChain_ = text;
    emit codecChainChanged();
}

void VideoPipeline::setEncoderChoice(const QString &value)
{
    if (encoderChoice_ == value)
        return;
    encoderChoice_ = value;
    emit encoderChoiceChanged();

    // Как и смена режима, смена кодировщика пересоздаёт пайплайн целиком.
    if (active() && currentRow_ >= 0)
        select(currentRow_);
}

void VideoPipeline::setResolutionChoice(const QString &value)
{
    if (resolutionChoice_ == value)
        return;
    resolutionChoice_ = value;
    emit resolutionChoiceChanged();
    // Разрешение влияет только на сетевой тракт; предпросмотр не трогаем.
    if (active() && serverEnabled_ && currentRow_ >= 0)
        select(currentRow_);
}

void VideoPipeline::setBitrateKbps(int value)
{
    value = qMax(0, value);
    if (bitrateKbps_ == value)
        return;
    bitrateKbps_ = value;
    emit bitrateKbpsChanged();
    if (active() && serverEnabled_ && currentRow_ >= 0)
        select(currentRow_);
}


void VideoPipeline::select(int row)
{
    teardown();
    setError({});
    currentRow_ = row;

    if (!videoItem_) {
        setError(QStringLiteral("Поверхность QML не задана"));
        return;
    }

#ifdef GROGAR_HAVE_PORTAL
    const quint32 portalTypes = sources_->portalTypes(row);
    if (portalTypes != 0) {
        pendingSourceName_ = sources_->nameAt(row);
        pendingPortalTypes_ = portalTypes;
        setPendingMessage(QStringLiteral("Выберите источник в системном диалоге…"));
        setPending(true);
        portal_->start(portalTypes);
        return;
    }
#endif

#ifdef Q_OS_WIN
    const quint64 hwnd = sources_->windowHandleAt(row);
    if (hwnd != 0) {
        startWgcWindow(hwnd, sources_->nameAt(row));
        return;
    }
#endif

    startWithSource(sources_->createElement(row), sources_->nameAt(row),
                    sources_->x11WindowAt(row));
}

#ifdef Q_OS_WIN
void VideoPipeline::startWgcWindow(quint64 hwnd, const QString &name)
{
    const QString helperPath = QDir(QCoreApplication::applicationDirPath())
                                   .filePath(QStringLiteral("GrogarWgcHelper.exe"));
    if (!QFile::exists(helperPath)) {
        setError(QStringLiteral("GrogarWgcHelper.exe не найден рядом с клиентом"));
        return;
    }

    pendingSourceName_ = name;
    wgcHwnd_ = hwnd;
    wgcStderr_.clear();
    wgcStdout_.clear();
    // B19: pid+counter предсказуемы — чужой процесс мог занять имя раньше
    // хелпера. Nonce знают только клиент и его дочерний процесс.
    const QString nonce = QUuid::createUuid().toString(QUuid::Id128).left(16);
    wgcPipeName_ = QStringLiteral("\\\\.\\pipe\\grogar-wgc-%1-%2-%3")
                       .arg(QCoreApplication::applicationPid())
                       .arg(++wgcCounter_)
                       .arg(nonce);
    setPendingMessage(QStringLiteral("Запуск захвата окна…"));
    setPending(true);

    wgcProcess_ = new QProcess(this);
    // Хелпер наследует GST_DEBUG_FILE клиента: оба процесса пишут в один файл
    // (sharing violation 32). Подставляем %p — GStreamer разведёт логи по pid.
    QProcessEnvironment helperEnv = QProcessEnvironment::systemEnvironment();
    const QString debugFile = helperEnv.value(QStringLiteral("GST_DEBUG_FILE"));
    if (!debugFile.isEmpty() && !debugFile.contains(QLatin1StringView("%p"))) {
        const QFileInfo info(debugFile);
        const QString suffix = info.completeSuffix();
        const QString name = info.baseName() + QStringLiteral("-%p")
            + (suffix.isEmpty() ? QString() : QStringLiteral(".") + suffix);
        helperEnv.insert(QStringLiteral("GST_DEBUG_FILE"), info.dir().filePath(name));
    }
    wgcProcess_->setProcessEnvironment(helperEnv);
    wgcProcess_->setProgram(helperPath);
    wgcProcess_->setArguments({ QString::number(hwnd), wgcPipeName_,
                                QString::number(QCoreApplication::applicationPid()) });

    // B35: READY — единственный триггер старта (гейт B46), а чанк stdout может
    // расщепить строку пополам. Копим буфер и сравниваем только целые строки.
    connect(wgcProcess_, &QProcess::readyReadStandardOutput, this, [this] {
        if (!wgcProcess_)
            return;
        wgcStdout_ += wgcProcess_->readAllStandardOutput();
        qsizetype end = 0;
        while ((end = wgcStdout_.indexOf('\n')) >= 0) {
            const QByteArray line = wgcStdout_.left(end).trimmed();
            wgcStdout_.remove(0, end + 1);
            if (line == QByteArrayLiteral("READY")) {
                onWgcReady(); // может убить хелпер: буфер больше не трогаем
                return;
            }
        }
        // Предохранитель: без перевода строки буфер не растёт бесконечно.
        if (wgcStdout_.size() > 64 * 1024)
            wgcStdout_.clear();
    });
    connect(wgcProcess_, &QProcess::readyReadStandardError, this, [this] {
        if (wgcProcess_)
            wgcStderr_ += QString::fromUtf8(wgcProcess_->readAllStandardError());
    });
    connect(wgcProcess_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            setError(QStringLiteral("Не удалось запустить GrogarWgcHelper"));
            teardown();
        }
    });
    connect(wgcProcess_, &QProcess::finished, this,
            [this](int exitCode, QProcess::ExitStatus) {
        // Штатная остановка (stopWgcHelper) отключает сигналы заранее,
        // сюда приходит только неожиданное завершение хелпера.
        QString message = wgcStderr_.trimmed();
        if (message.isEmpty())
            message = QStringLiteral("Хелпер захвата окна завершился (код %1)").arg(exitCode);
        setError(message);
        teardown();
    });
    wgcProcess_->start();
}

void VideoPipeline::onWgcReady()
{
    if (!wgcProcess_)
        return;

    GstElement *source = gst_element_factory_make("d3d11ipcsrc", nullptr);
    if (!source) {
        setError(QStringLiteral("Элемент GStreamer d3d11ipcsrc недоступен"));
        teardown();
        return;
    }
    g_object_set(source,
                 "pipe-name", wgcPipeName_.toUtf8().constData(),
                 "do-timestamp", TRUE,
                 nullptr);

    // B46/C-11: caps-гейт ДО сборки пайплайна. d3d11ipcsrc — live-источник:
    // IPC-клиент создаётся в start() при активации пада, то есть на переходе
    // READY→PAUSED, а НЕ на NULL→READY. В READY клиента ещё нет, и query_caps
    // мгновенно отдаёт шаблон пада (не fixed) — гейт всегда отказывал. Поэтому
    // переводим источник в PAUSED: пад активируется, клиент подключается к pipe
    // хелпера, и query_caps ждёт CONFIG (реальные caps) до connection-timeout.
    // Live → NO_PREROLL (не FAILURE). Запрос однопоточный (пайплайн не собран).
    if (gst_element_set_state(source, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE) {
        if (wgcProcess_)
            wgcStderr_ += QString::fromUtf8(wgcProcess_->readAllStandardError());
        gst_object_unref(source);
        setError(QStringLiteral("Не удалось подключиться к хелперу захвата окна.\n"
                                "stderr хелпера: %1")
                     .arg(wgcStderr_.trimmed().isEmpty()
                              ? QStringLiteral("(пусто)") : wgcStderr_.trimmed()));
        teardown();
        return;
    }
    GstPad *srcPad = gst_element_get_static_pad(source, "src");
    GstCaps *caps = srcPad ? gst_pad_query_caps(srcPad, nullptr) : nullptr;
    if (srcPad)
        gst_object_unref(srcPad);
    const bool haveCaps = caps && gst_caps_is_fixed(caps);
    // Диагностика B46: шаблон пада вместо реальных caps = CONFIG от хелпера не
    // дошёл (таймаут/обрыв соединения). Показываем caps, pipe и stderr хелпера.
    QString capsText = QStringLiteral("(null)");
    if (caps) {
        gchar *capsStr = gst_caps_to_string(caps);
        capsText = QString::fromUtf8(capsStr);
        g_free(capsStr);
        gst_caps_unref(caps);
    }
    if (!haveCaps) {
        // Добираем stderr до teardown: после disconnect он уже не придёт.
        if (wgcProcess_)
            wgcStderr_ += QString::fromUtf8(wgcProcess_->readAllStandardError());
        gst_element_set_state(source, GST_STATE_NULL);
        gst_object_unref(source);
        setError(QStringLiteral("Хелпер захвата окна не отдал формат кадров.\n"
                                "pipe: %1\ncaps: %2\nstderr хелпера: %3")
                     .arg(wgcPipeName_, capsText,
                          wgcStderr_.trimmed().isEmpty()
                              ? QStringLiteral("(пусто)") : wgcStderr_.trimmed()));
        teardown();
        return;
    }

    setPending(false);
    startWithSource(source, pendingSourceName_);
    if (active())
        wgcWindowTimer_.start(250);
}

void VideoPipeline::stopWgcHelper()
{
    wgcWindowTimer_.stop();
    wgcHwnd_ = 0;
    if (!wgcProcess_)
		return;
	// До kill: после disconnect сигналы stderr больше не придут.
	wgcStderr_ += QString::fromUtf8(wgcProcess_->readAllStandardError());
	if (!wgcStderr_.trimmed().isEmpty())
		qInfo() << "WGC-хелпер stderr:" << wgcStderr_.trimmed();
	wgcProcess_->disconnect(this);
    wgcProcess_->kill();
    wgcProcess_->waitForFinished(2000);
    wgcProcess_->deleteLater();
    wgcProcess_ = nullptr;
}

void VideoPipeline::pollWgcWindow()
{
    if (wgcHwnd_ != 0 && !IsWindow(reinterpret_cast<HWND>(wgcHwnd_))) {
        setError(QStringLiteral("Окно больше недоступно"));
        teardown();
    }
}
#endif

GstElement *VideoPipeline::createOutput()
{
    GstElement *sink = gst_element_factory_make(kSinkFactory, nullptr);
    if (!sink) {
        setError(QStringLiteral("Не удалось создать %1").arg(QLatin1StringView(kSinkFactory)));
        return nullptr;
    }
    g_object_set(sink, "widget", videoItem_.data(), "force-aspect-ratio", TRUE, nullptr);
#ifndef Q_OS_WIN
    GstElement *output = gst_element_factory_make("glsinkbin", nullptr);
    if (!output) {
        gst_object_unref(sink);
        setError(QStringLiteral("Не удалось создать glsinkbin"));
        return nullptr;
    }
    // B13: поглощаем floating-ссылку до передачи в свойство: "sink" glsinkbin
    // (gst_bin_set_sink) берёт собственную ссылку, наша освободжается unref'ом ниже.
    // Без ref_sink g_object_set+unref обнуляли refcount и убивали элемент.
    gst_object_ref_sink(sink);
    g_object_set(output, "sink", sink, nullptr);
    gst_object_unref(sink);
    return output;
#else
    // Windows: возвращаем sink как есть — floating-ссылку поглотит gst_bin_add.
    // Здесь ref_sink/unref запрещён: элемент будет уничтожен до возврата.
    return sink;
#endif
}

GstElement *VideoPipeline::createLeakyQueue()
{
    GstElement *queue = gst_element_factory_make("queue", nullptr);
    if (!queue) {
        setError(QStringLiteral("Не удалось создать очередь"));
        return nullptr;
    }
    // Живой источник без очереди даёт basesink warning о нехватке буферизации
    // под processing deadline; leaky=downstream сбрасывает устаревшие кадры.
    g_object_set(queue,
                 "max-size-buffers", 3u,
                 "max-size-bytes", 0u,
                 "max-size-time", static_cast<guint64>(0),
                 "leaky", 2,
                 nullptr);
    return queue;
}

// B43: pipewiresrc превращает peer-caps в список EnumFormat для pw_stream_connect.
// Фиксированный размер из capsfilter'а доходит до источника через caps-query:
// videoscale добавляет диапазонные структуры, но фиксированную оставляет первой
// (лог: "caps of peer: ...width=640,height=368..."). Нода такой формат отвергает:
// "error set output format: -22". capsfilter-барьеры не лечат — они пересекают
// caps, а не переписывают результат. Здесь правим именно результат: убираем
// width/height, источник берёт native-размер, масштаб делает videoscale ниже.
GstPadProbeReturn VideoPipeline::onSourceCapsQuery(GstPad *pad, GstPadProbeInfo *info, gpointer)
{
    GstQuery *query = GST_PAD_PROBE_INFO_QUERY(info);
    if (GST_QUERY_TYPE(query) != GST_QUERY_CAPS)
        return GST_PAD_PROBE_OK;
    // pad — sink-пад первого звена после источника. Прогоняем запрос через своё
    // звено вниз, как это сделал бы дефолтный обработчик, затем правим ответ.
    // Реентерии нет: probe висит на sink-паде, запрос идёт с src-пада.
    GstElement *element = gst_pad_get_parent_element(pad);
    if (!element)
        return GST_PAD_PROBE_OK;
    GstPad *src = gst_element_get_static_pad(element, "src");
    if (!src) {
        gst_object_unref(element);
        return GST_PAD_PROBE_OK;
    }
    const bool answered = gst_pad_query(src, query);
    gst_object_unref(src);
    gst_object_unref(element);
    if (!answered)
        return GST_PAD_PROBE_DROP;
    GstCaps *caps = nullptr;
    gst_query_parse_caps_result(query, &caps); // transfer none
    if (!caps || gst_caps_is_any(caps) || gst_caps_is_empty(caps))
        return GST_PAD_PROBE_HANDLED;
    GstCaps *loose = gst_caps_new_empty();
    for (guint i = 0; i < gst_caps_get_size(caps); ++i) {
        GstStructure *s = gst_structure_copy(gst_caps_get_structure(caps, i));
        gst_structure_remove_fields(s, "width", "height", nullptr);
        gst_caps_append_structure(loose, s);
    }
    gst_query_set_caps_result(query, loose);
    gst_caps_unref(loose);
    return GST_PAD_PROBE_HANDLED;
}

void VideoPipeline::startWithSource(GstElement *source, const QString &name, quint32 x11Window)
{
    if (!source) {
        setError(QStringLiteral("Не удалось создать источник"));
        return;
    }

    // Звенья в порядке потока. Пока они не в bin, владение у нас.
    QVector<GstElement *> chain{ source };
    const auto discard = [&chain] {
        for (GstElement *element : chain)
            gst_object_unref(element);
    };

#ifdef GROGAR_HAVE_X11
    if (x11Window != 0) {
        GstElement *crop = gst_element_factory_make("videocrop", nullptr);
        if (!crop) {
            discard();
            setError(QStringLiteral("Не удалось создать videocrop"));
            return;
        }
        const QRect geometry = X11Capture::windowGeometry(x11Window);
        if (!geometry.isValid()) {
            gst_object_unref(crop);
            discard();
            setError(QStringLiteral("Окно больше недоступно"));
            return;
        }
        x11WindowId_ = x11Window;
        x11Crop_ = crop;
        x11Geometry_ = geometry;
        QScreen *primary = QGuiApplication::primaryScreen();
        x11RootSize_ = primary->virtualSize() * primary->devicePixelRatio();
        applyX11Crop(geometry);
        chain.append(crop);
    }
#endif

    if (serverEnabled_) {
        // Отправка: encoder → parser → rtppay → webrtcbin. Приём строится по pad-added.
        const QVector<GstElement *> stages = createServerStages();
        if (stages.isEmpty()) {
            discard();
            return;
        }
        chain.append(stages);

        // webrtcbin выдаёт sink-пад только при наличии ICE/DTLS-элементов в реестре
        // (gstwebrtcbin.c: _have_nice_elements/_have_dtls_elements). Без них запрос
        // пада возвращает NULL, линковка рвётся на шаблонных caps, а MISSING_PLUGIN
        // уходит на bus, который до запуска пайплайна никто не читает.
        QStringList missing;
        for (const char *feature : { "nicesrc", "nicesink", "dtlsenc", "dtlsdec" }) {
            GstPluginFeature *f = gst_registry_lookup_feature(gst_registry_get(), feature);
            if (f)
                gst_object_unref(f);
            else
                missing.append(QLatin1StringView(feature));
        }
        if (!missing.isEmpty()) {
            discard();
            setError(QStringLiteral("Не хватает элементов GStreamer: %1.\n"
                                    "Debian: sudo apt install gstreamer1.0-nice "
                                    "gstreamer1.0-plugins-bad")
                         .arg(missing.join(QStringLiteral(", "))));
            return;
        }

        webrtc_ = gst_element_factory_make("webrtcbin", "grogar-webrtc");
        if (!webrtc_) {
            discard();
            setError(QStringLiteral("Элемент GStreamer webrtcbin недоступен"));
            return;
        }
        // Джиттер-буфер живёт внутри webrtcbin (rtpjitterbuffer), задержка — его latency.
        // 100 мс — решение пользователя, не повышать. При WAN-RTT больше окна
        // буфера повтор по NACK не успевает: потери закрывает FEC 25%, а не задержка.
		g_object_set(webrtc_, "latency", 100u, nullptr);
        g_signal_connect(webrtc_, "on-negotiation-needed", G_CALLBACK(onNegotiationNeeded), this);
        g_signal_connect(webrtc_, "on-ice-candidate", G_CALLBACK(onIceCandidate), this);
        g_signal_connect(webrtc_, "pad-added", G_CALLBACK(onPadAdded), this);
        g_signal_connect(webrtc_, "notify::ice-connection-state",
                         G_CALLBACK(onWebrtcStateNotify), nullptr);
        g_signal_connect(webrtc_, "notify::connection-state",
                         G_CALLBACK(onWebrtcStateNotify), nullptr);
        chain.append(webrtc_);
    } else {
        GstElement *queue = createLeakyQueue();
        GstElement *output = createOutput();
        if (!queue || !output) {
            if (queue)
                gst_object_unref(queue);
            if (output)
                gst_object_unref(output);
            discard();
            return;
        }
        chain.append(queue);
        chain.append(output);
    }

    {
        QMutexLocker locker(&receiveProbeMutex_);
        receiveProbeAllowed_ = true;
    }
    pipeline_ = gst_pipeline_new("grogar-preview");
    mainChain_ = chain; // B11: атрибуция ошибок bus; элементы живут в bin до teardown
    for (GstElement *element : chain)
        gst_bin_add(GST_BIN(pipeline_), element);

    for (qsizetype i = 1; i < chain.size(); ++i) {
        if (!gst_element_link(chain[i - 1], chain[i])) {
            // Одних имён элементов мало: показываем caps отправного пада и sink-шаблонов
            // приёмника, чтобы было видно, что именно не согласовалось.
            GstPad *srcPad = gst_element_get_static_pad(chain[i - 1], "src");
            GstCaps *srcCaps = srcPad ? gst_pad_query_caps(srcPad, nullptr) : nullptr;
            gchar *srcText = srcCaps ? gst_caps_to_string(srcCaps) : nullptr;
            GstCaps *dstCaps = gst_caps_new_empty();
            for (GList *l = gst_element_get_pad_template_list(chain[i]); l; l = l->next) {
                auto *t = static_cast<GstPadTemplate *>(l->data);
                if (GST_PAD_TEMPLATE_DIRECTION(t) == GST_PAD_SINK)
                    gst_caps_append(dstCaps, gst_caps_copy(gst_pad_template_get_caps(t)));
            }
            gchar *dstText = gst_caps_to_string(dstCaps);
            qWarning() << "Линковка" << GST_ELEMENT_NAME(chain[i - 1]) << "->"
                       << GST_ELEMENT_NAME(chain[i]) << "не удалась; src caps:"
                       << (srcText ? srcText : "(нет)") << "; sink caps:" << dstText;
            setError(QStringLiteral("Не согласовали формат: %1 → %2\nsrc: %3\nsink: %4")
                         .arg(QLatin1StringView(GST_ELEMENT_NAME(chain[i - 1])),
                              QLatin1StringView(GST_ELEMENT_NAME(chain[i])),
                              QString::fromUtf8(srcText ? srcText : "(нет)"),
                              QString::fromUtf8(dstText)));
            g_free(srcText);
            g_free(dstText);
            if (srcCaps)
                gst_caps_unref(srcCaps);
            gst_caps_unref(dstCaps);
            if (srcPad)
                gst_object_unref(srcPad);
            // Настоящая причина могла уже лечь на bus (например MISSING_PLUGIN от
            // webrtcbin) — шаблонные caps выше её не показывают, а teardown её выбросит.
            if (GstBus *bus = gst_element_get_bus(pipeline_)) {
                while (GstMessage *msg = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR)) {
                    GError *err = nullptr;
                    gst_message_parse_error(msg, &err, nullptr);
                    if (err) {
                        setError(error_ + QStringLiteral("\nGStreamer: %1")
                                              .arg(QString::fromUtf8(err->message)));
                        g_clear_error(&err);
                    }
                    gst_message_unref(msg);
                }
                gst_object_unref(bus);
            }
            teardown();
            return;
        }
    }

	// B43: peer-query источника приходит именно на sink-пад первого звена
	// (в логе: [sys-caps:sink] ... with filter ANY). Только pipewiresrc.
	if (serverEnabled_ && chain.size() > 1) {
		GstElementFactory *factory = gst_element_get_factory(source); // transfer none
		const gchar *name = factory ? gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)) : nullptr;
		if (name && g_str_equal(name, "pipewiresrc")) {
			if (GstPad *sink = gst_element_get_static_pad(chain[1], "sink")) {
				gst_pad_add_probe(sink, GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM,
								  onSourceCapsQuery, nullptr, nullptr);
				gst_object_unref(sink);
			}
		}
	}
	if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
	QString reason = QStringLiteral("Не удалось запустить пайплайн");
		// Bus может быть пуст: некоторые элементы отказывают без ERROR.
		// Показываем состояние каждого звена — какое не дошло до PLAYING, то и виновник.
		for (GstElement *element : chain) {
			GstState state = GST_STATE_NULL, pending = GST_STATE_VOID_PENDING;
			gst_element_get_state(element, &state, &pending, 0);
			qWarning() << "Состояние" << GST_ELEMENT_NAME(element) << ":"
					   << gst_element_state_get_name(state)
					   << "| pending:" << gst_element_state_get_name(pending);
		}
		if (GstBus *bus = gst_element_get_bus(pipeline_)) {
			while (GstMessage *msg = gst_bus_pop_filtered(bus,
					 static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_WARNING))) {
				GError *err = nullptr;
				gchar *debug = nullptr;
				const bool isError = GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR;
				if (isError)
					gst_message_parse_error(msg, &err, &debug);
				else
					gst_message_parse_warning(msg, &err, &debug);
				qWarning() << "GStreamer" << (isError ? "ERROR" : "WARNING")
						   << "от" << GST_MESSAGE_SRC_NAME(msg) << ":"
						   << (err ? err->message : "?") << "| debug:" << (debug ? debug : "(нет)");
				if (isError && err)
					reason += QStringLiteral("\n%1: %2")
						.arg(QLatin1StringView(GST_MESSAGE_SRC_NAME(msg)),
							 QString::fromUtf8(err->message));
				g_clear_error(&err);
				g_free(debug);
				gst_message_unref(msg);
			}
			gst_object_unref(bus);
		}
		setError(reason);
		teardown();
		return;
	}

    if (serverEnabled_) {
        // FEC (RED + ULPFEC) — встроенный механизм webrtcbin; включить до create-offer,
        // чтобы RED/ULPFEC попали в SDP. Сервер пересылает их прозрачно.
        GObject *transceiver = nullptr;
        g_signal_emit_by_name(webrtc_, "get-transceiver", 0, &transceiver);
        if (transceiver) {
            g_object_set(transceiver,
			"fec-type", GST_WEBRTC_FEC_TYPE_ULP_RED,
			"fec-percentage", 25u,
			"do-nack", TRUE,   // включает NACK-ретрансмиссию; без неё responder на сервере простаивает
			nullptr);
            g_object_unref(transceiver);
        }

		// B24: гарантируем наличие свежего экземпляра SignalingClient
		if (!signaling_) {
			connectSignaling();
		}
		signalingConnected_ = false;
		signalingClosing_ = false;
		negotiationRequested_ = false;
		negotiationStarted_ = false;
		remoteDescriptionSet_ = false;
		pendingCandidates_.clear();
		QUrl url(serverAddress_.trimmed());
		if (url.scheme() != QLatin1StringView("ws") && url.scheme() != QLatin1StringView("wss"))
			url = QUrl(QStringLiteral("ws://") + serverAddress_.trimmed());
		qInfo() << "Сигналинг: подключаемся к" << url.toString();
		signaling_->connectToServer(url);
    }

    setCurrentSource(name);
    emit activeChanged();
    busTimer_.start(100);

#ifdef GROGAR_HAVE_X11
    if (x11WindowId_ != 0)
        x11Timer_.start(250);
#endif
}

#ifdef GROGAR_HAVE_X11
void VideoPipeline::applyX11Crop(const QRect &geometry)
{
    const int left = qMax(0, geometry.x());
    const int top = qMax(0, geometry.y());
    const int right = qMax(0, x11RootSize_.width() - geometry.x() - geometry.width());
    const int bottom = qMax(0, x11RootSize_.height() - geometry.y() - geometry.height());
    g_object_set(x11Crop_, "left", left, "top", top, "right", right, "bottom", bottom, nullptr);
}

void VideoPipeline::pollX11Window()
{
    if (!pipeline_ || x11WindowId_ == 0)
        return;

    const QRect geometry = X11Capture::windowGeometry(x11WindowId_);
    if (!geometry.isValid()) {
        setError(QStringLiteral("Окно больше недоступно"));
        teardown();
        return;
    }
    if (geometry == x11Geometry_)
        return;

    x11Geometry_ = geometry;
    applyX11Crop(geometry);
}
#endif

// Звенья отправки: приведение к системной памяти → encoder → parser → rtppay.
// Отправитель выбирает кодировщик (авто или вручную); декодировщик подбирается на приёме.
QVector<GstElement *> VideoPipeline::createServerStages()
{
    QVector<GstElement *> stages;
    const auto discard = [&stages] {
        for (GstElement *element : stages)
            gst_object_unref(element);
    };

#ifdef Q_OS_WIN
    // Экран отдаёт кадры в памяти D3D11, кодировщик ждёт системную память.
    // Для системных буферов d3d11download работает как passthrough.
    GstElement *download = gst_element_factory_make("d3d11download", nullptr);
    if (!download) {
        setError(QStringLiteral("Не удалось создать d3d11download"));
        return {};
    }
    stages.append(download);
#endif

    // Барьер системной памяти сразу после источника (Windows: после d3d11download).
    // pipewiresrc отдаёт downstream-caps как EnumFormat в PipeWire; портал-нода
    // фиксирована по native-формату. Фиксированные VAMemory-caps кодировщика,
    // просочившись наверх, дают -22 EINVAL. video/x-raw без memory-фич отсекает
    // VAMemory/DMABuf; videoscale ниже расширяет size уже в системной памяти.
    GstElement *sysBarrier = gst_element_factory_make("capsfilter", "sys-caps");
    if (!sysBarrier) {
        discard();
        setError(QStringLiteral("Не удалось создать capsfilter"));
        return {};
    }
    GstCaps *sysCaps = gst_caps_from_string("video/x-raw");
    g_object_set(sysBarrier, "caps", sysCaps, nullptr);
    gst_caps_unref(sysCaps);
    stages.append(sysBarrier);

    GstElement *convert = gst_element_factory_make("videoconvert", nullptr);
    if (!convert) {
        discard();
        setError(QStringLiteral("Не удалось создать videoconvert"));
        return {};
    }
    stages.append(convert);

    const EncoderEntry *entry = nullptr;
    GstElement *encoder = nullptr;
    QString encoderName;
    if (encoderChoice_ == QLatin1StringView("auto")) {
        for (const EncoderEntry &candidate : kEncoders) {
            if (!candidate.autoPick)
                continue;
            encoder = makeFirstAvailable({ &candidate.factory, 1 }, encoderName);
            if (encoder) {
                entry = &candidate;
                break;
            }
        }
        if (!encoder) {
            discard();
            setError(QStringLiteral("Нет доступного кодировщика"));
            return {};
        }
    } else {
        for (const EncoderEntry &candidate : kEncoders) {
            if (encoderChoice_ == QLatin1StringView(candidate.factory)) {
                entry = &candidate;
                break;
            }
        }
        if (!entry) {
            discard();
            setError(QStringLiteral("Неизвестный кодировщик: %1").arg(encoderChoice_));
            return {};
        }
        encoder = makeFirstAvailable({ &entry->factory, 1 }, encoderName);
        if (!encoder) {
            discard();
            setError(QStringLiteral("Кодировщик %1 недоступен").arg(encoderChoice_));
            return {};
        }
    }
    // videoconvert фиксирует первый общий формат, и не для всех кодировщиков он
    // рабочий: x265enc уходит в Y444 → main-444 (аппаратный декодер не примет),
    // mfh265enc — в VUYA, который Media Foundation отвергает на SetInputType.
    // Задаём вход явно; MF ещё требует чётных размеров — videoscale округляет.
    const bool isMF = encoderName == QLatin1StringView("mfh264enc")
                   || encoderName == QLatin1StringView("mfh265enc");
    const bool isX26x = encoderName == QLatin1StringView("x264enc")
                     || encoderName == QLatin1StringView("x265enc");
    // Разрешение: auto = как у источника (без videoscale). Иначе вписываем кадр
	// в выбранный размер с сохранением пропорций (add-borders — чёрные поля).
	int targetWidth = 0, targetHeight = 0;
	if (resolutionChoice_ != QLatin1StringView("auto")) {
		const auto parts = QStringView(resolutionChoice_).split(u'x');
		if (parts.size() == 2) {
			targetWidth = parts[0].toInt();
			targetHeight = parts[1].toInt();
		}
	}
	
	
	const bool hasSize = targetWidth > 0 && targetHeight > 0;
	// B45: фильтр формата ставим ВСЕГДА в сетевом режиме. При NVENC + «авто»
	// без фильтра вход кодировщика не фиксирован: videoconvert выбирает первый
	// общий формат (RGB/Y444) → Main-444 → аппаратный декодер не принимает.
	// videoscale нужен только MF (чётные размеры) и при явном пресете размера.
	if (isMF || hasSize) {
		GstElement *scale = gst_element_factory_make("videoscale", nullptr);
		if (!scale) {
			gst_object_unref(encoder);
			discard();
			setError(QStringLiteral("Не удалось создать videoscale"));
			return {};
		}
		g_object_set(scale, "add-borders", TRUE, nullptr);
		stages.append(scale);
	}
	GstElement *filter = gst_element_factory_make("capsfilter", nullptr);
	if (!filter) {
		gst_object_unref(encoder);
		discard();
		setError(QStringLiteral("Не удалось создать capsfilter"));
		return {};
	}
	// Формат фиксируем ВСЕГДА: без него videoscale + videoconvert уводят
	// NVENC в RGB/Y444 → Main-444 (profile-id=4 в caps приёма), который
	// d3d11h265dec не принимает → not-negotiated → фатальный "Internal data
	// stream error". Программные ждут I420, аппаратные (nv/mf/qsv/amf/va) — NV12.
	const bool isSoftware = isX26x
		|| encoderName == QLatin1StringView("openh264enc")
		|| encoderName == QLatin1StringView("svtav1enc");
	QString capsText = QStringLiteral("video/x-raw");
	capsText += isSoftware ? QStringLiteral(",format=I420") : QStringLiteral(",format=NV12");
	if (hasSize)
		capsText += QStringLiteral(",width=%1,height=%2").arg(targetWidth).arg(targetHeight);
	GstCaps *inputCaps = gst_caps_from_string(capsText.toUtf8().constData());
	g_object_set(filter, "caps", inputCaps, nullptr);
	gst_caps_unref(inputCaps);
	stages.append(filter);
	
	
    stages.append(encoder);

    const char *parserFactory = parserFor(entry->codec);
    GstElement *parser = gst_element_factory_make(parserFactory, nullptr);
    if (!parser) {
        discard();
        setError(QStringLiteral("Не удалось создать %1").arg(QLatin1StringView(parserFactory)));
        return {};
    }
    if (entry->codec != Codec::AV1) {
        // SPS/PPS (для HEVC ещё и VPS) перед каждым ключевым кадром: получатель,
        // подключившийся позже потока, должен суметь начать декодирование с произвольного IDR.
        g_object_set(parser, "config-interval", -1, nullptr);
    }
    stages.append(parser);

    GstElement *pay = gst_element_factory_make(payloaderFor(entry->codec), nullptr);
    if (!pay) {
        discard();
        setError(QStringLiteral("Не удалось создать %1")
                     .arg(QLatin1StringView(payloaderFor(entry->codec))));
        return {};
    }
    g_object_set(pay, "pt", 96u, "mtu", 1200u, nullptr);
    if (entry->codec != Codec::AV1)
        g_object_set(pay, "config-interval", -1, nullptr);
    stages.append(pay);

    if (encoderName == QLatin1StringView("x264enc") || encoderName == QLatin1StringView("x265enc")) {
		gst_util_set_object_arg(G_OBJECT(encoder), "tune", "zerolatency");
		gst_util_set_object_arg(G_OBJECT(encoder), "speed-preset", "ultrafast");
	} else if (encoderName.startsWith(QLatin1StringView("nv"))) {
		// CBR сглаживает IDR-берсты (причина дропа в прошлой итерации).
		// gop-size 60 ≈ 2 с при 30 fps — ограничивает накопление ошибок декодера.
		g_object_set(encoder, "gop-size", 60, "zerolatency", TRUE, nullptr);
		gst_util_set_object_arg(G_OBJECT(encoder), "rc-mode", "cbr");
		gst_util_set_object_arg(G_OBJECT(encoder), "tune", "ultra-low-latency");
	}
	// Битрейт: явный из UI либо эвристика от negotiated caps (probe до set_format).
	// Хардкода больше нет; единицы per-плагин определяет applyBitrateKbps.
	if (bitrateKbps_ > 0) {
		applyBitrateKbps(encoder, static_cast<guint>(bitrateKbps_));
		if (encoderName.startsWith(QLatin1StringView("nv")))
			applyNvencBurstCap(encoder, static_cast<guint>(bitrateKbps_));
	} else {
		GstPad *sinkPad = gst_element_get_static_pad(encoder, "sink");
		auto *ctx = new BitrateProbeCtx{ encoder, entry->codec,
			encoderName.startsWith(QLatin1StringView("nv")) };
		gst_pad_add_probe(sinkPad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
			onEncoderCapsProbe, ctx,
			[](gpointer p) { delete static_cast<BitrateProbeCtx *>(p); });
		gst_object_unref(sinkPad);
	}

    qInfo() << "Отправка: кодек" << codecLabel(entry->codec) << ", кодировщик" << encoderName;
    setCodecChain(QStringLiteral("%1 · %2 → сервер")
                      .arg(QLatin1StringView(codecLabel(entry->codec)), encoderName));
    return stages;
}

void VideoPipeline::connectSignaling()
{
    signaling_ = new SignalingClient(this);

    connect(signaling_, &SignalingClient::connected, this, [this] {
        qInfo() << "Сигналинг: соединён с" << serverAddress_;
        signalingConnected_ = true;
        createOfferIfReady();
    });
    connect(signaling_, &SignalingClient::disconnected, this, [this] {
        qInfo() << "Сигналинг: соединение закрыто";
        if (signalingClosing_) {
            signalingClosing_ = false;
            return;
        }
        if (active() && serverEnabled_) {
            setError(QStringLiteral("Соединение с сервером закрыто"));
            teardown();
        }
    });
    connect(signaling_, &SignalingClient::errorOccurred, this, [this](const QString &message) {
        if (signalingClosing_)
            return;
        setError(QStringLiteral("Сигналинг: %1").arg(message));
        if (active())
            teardown();
    });
    connect(signaling_, &SignalingClient::answerReceived, this,
            [this](const QString &sdp) { handleAnswer(sdp); });
    connect(signaling_, &SignalingClient::candidateReceived, this,
            [this](const QString &candidate, const QString &, uint mlineIndex) {
        handleRemoteCandidate(candidate, mlineIndex);
    });
}

void VideoPipeline::createOfferIfReady()
{
    if (!webrtc_ || negotiationStarted_ || !negotiationRequested_ || !signalingConnected_)
        return;
    negotiationStarted_ = true;

    auto *ctx = new OfferCtx{ this, GST_ELEMENT(gst_object_ref(webrtc_)) };
    GstPromise *promise = gst_promise_new_with_change_func(onOfferCreated, ctx, nullptr);
    g_signal_emit_by_name(webrtc_, "create-offer", nullptr, promise);
}

void VideoPipeline::onNegotiationNeeded(GstElement *, gpointer userData)
{
    auto *self = static_cast<VideoPipeline *>(userData);
    QMetaObject::invokeMethod(self, [self] {
        self->negotiationRequested_ = true;
        self->createOfferIfReady();
    }, Qt::QueuedConnection);
}

void VideoPipeline::onIceCandidate(GstElement *, guint mlineIndex, gchar *candidate,
                                   gpointer userData)
{
    auto *self = static_cast<VideoPipeline *>(userData);
    const QString text = QString::fromUtf8(candidate);
    // libjuice на сервере хранит не более 30 удалённых кандидатов, и TCP-кандидаты
    // тоже занимают слоты, хотя сервер их не использует. Не отправляем их вовсе.
    const auto fields = QStringView(text).split(u' ');
    if (fields.size() > 2 && fields[2].compare(QStringView(u"tcp"), Qt::CaseInsensitive) == 0)
        return;
    QMetaObject::invokeMethod(self, [self, mlineIndex, text] {
        if (self->signaling_ && self->signalingConnected_)
            self->signaling_->sendCandidate(text, mlineIndex);
    }, Qt::QueuedConnection);
}

void VideoPipeline::onPadAdded(GstElement *, GstPad *pad, gpointer userData)
{
    if (GST_PAD_DIRECTION(pad) != GST_PAD_SRC)
        return;
    auto *self = static_cast<VideoPipeline *>(userData);
    gst_object_ref(pad);
    // Эхо-сервер возвращает RTP почти мгновенно. Probe обязан встать СИНХРОННО,
    // до первого буфера на паду: иначе NOT_LINKED поднимается до nicesrc и
    // basesrc постит фатальный "Internal data stream error". Перенос установки
    // в queued-вызов это ломает (проверено). Гонка с teardown закрывается
    // мьютексом + флагом receiveProbeAllowed_ (B12).
    {
        QMutexLocker locker(&self->receiveProbeMutex_);
        if (self->receiveProbeAllowed_ && self->receiveProbeId_ == 0) {
            self->receiveProbePad_ = pad;
            self->receiveProbeId_ =
                gst_pad_add_probe(pad,
                    static_cast<GstPadProbeType>(GST_PAD_PROBE_TYPE_BLOCK |
                    GST_PAD_PROBE_TYPE_BUFFER),
                    onReceiveBlockProbe, nullptr, nullptr);
        }
    }
    QMetaObject::invokeMethod(self, [self, pad] { self->handleWebrtcPad(pad); },
                              Qt::QueuedConnection);
}

void VideoPipeline::onOfferCreated(GstPromise *promise, gpointer userData)
{
    auto *ctx = static_cast<OfferCtx *>(userData);
    GstWebRTCSessionDescription *offer = nullptr;
    if (const GstStructure *reply = gst_promise_get_reply(promise))
        gst_structure_get(reply, "offer", GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &offer, nullptr);
    gst_promise_unref(promise);

    if (offer) {
        g_signal_emit_by_name(ctx->webrtc, "set-local-description", offer, nullptr);
        const QString sdp = QString::fromUtf8(gst_sdp_message_as_text(offer->sdp));
        gst_webrtc_session_description_free(offer);

        VideoPipeline *self = ctx->pipeline;
        QMetaObject::invokeMethod(self, [self, sdp] {
            if (self->signaling_ && self->webrtc_) {
                qInfo() << "Сигналинг: offer отправлен";
                self->signaling_->sendOffer(sdp);
            }
        }, Qt::QueuedConnection);
    }

    gst_object_unref(ctx->webrtc);
    delete ctx;
}

void VideoPipeline::handleAnswer(const QString &sdp)
{
    if (!webrtc_)
        return;
    qInfo() << "Сигналинг: answer получен";

    GstSDPMessage *message = nullptr;
    if (gst_sdp_message_new_from_text(sdp.toUtf8().constData(), &message) != GST_SDP_OK ||
        !message) {
        setError(QStringLiteral("Некорректный SDP answer"));
        return;
    }
    GstWebRTCSessionDescription *answer =
        gst_webrtc_session_description_new(GST_WEBRTC_SDP_TYPE_ANSWER, message);
    g_signal_emit_by_name(webrtc_, "set-remote-description", answer, nullptr);
    gst_webrtc_session_description_free(answer);

    remoteDescriptionSet_ = true;
    for (const auto &[mlineIndex, candidate] : pendingCandidates_)
        g_signal_emit_by_name(webrtc_, "add-ice-candidate", mlineIndex,
                              candidate.toUtf8().constData());
    pendingCandidates_.clear();
}

void VideoPipeline::handleRemoteCandidate(const QString &candidate, uint mlineIndex)
{
    if (!webrtc_)
        return;
    if (!remoteDescriptionSet_) {
        pendingCandidates_.append({ mlineIndex, candidate });
        return;
    }
    g_signal_emit_by_name(webrtc_, "add-ice-candidate", mlineIndex,
                          candidate.toUtf8().constData());
}

void VideoPipeline::handleWebrtcPad(GstPad *pad)
{
    if (!pipeline_ || !webrtc_) {
        gst_object_unref(pad);
        return;
    }
    GstCaps *caps = gst_pad_get_current_caps(pad);
    gchar *capsText = caps ? gst_caps_to_string(caps) : nullptr;
    qInfo() << "Приём: pad-added, caps:" << (capsText ? capsText : "(ещё нет)");
    g_free(capsText);
    if (caps)
        gst_caps_unref(caps);
    if (buildReceiveChain(pad)) {
        gst_object_unref(pad);
        return;
    }
    if (pendingPad_) { // второй видеотрек в эхо-режиме не ожидается
        gst_object_unref(pad);
        return;
    }
    // Caps ещё не готовы (encoding-name появится позже) — ждём notify::caps.
    pendingPad_ = pad;
    g_signal_connect(pad, "notify::caps", G_CALLBACK(onPadCapsReady), this);
}

void VideoPipeline::onPadCapsReady(GstPad *pad, GParamSpec *, gpointer userData)
{
    auto *self = static_cast<VideoPipeline *>(userData);
    g_signal_handlers_disconnect_by_func(pad, reinterpret_cast<gpointer>(onPadCapsReady),
                                         userData);
    // notify::caps приходит из потокового потока webrtcbin. Строить приёмный тракт и
    // тем более teardown (QTimer, QWebSocket, set_state(NULL)) можно только в потоке
    // пайплайна: иначе Qt-объекты трогаются из чужого потока, а смена состояния
    // дедлочится с главным потоком на блокировках bin.
    gst_object_ref(pad);
    QMetaObject::invokeMethod(self, [self, pad] {
        if (self->pendingPad_ == pad && self->pipeline_ && self->webrtc_) {
            if (self->buildReceiveChain(pad)) {
                // Неудачная линковка внутри buildReceiveChain зовёт teardown,
                // который сам освобождает pendingPad_.
                if (self->pendingPad_ == pad) {
                    self->pendingPad_ = nullptr;
                    gst_object_unref(pad);
                }
            } else {
                g_signal_connect(pad, "notify::caps", G_CALLBACK(onPadCapsReady), self);
            }
        }
        gst_object_unref(pad);
    }, Qt::QueuedConnection);
}

// Блокирующая probe: держит буфер на приёмном pad, пока main-thread не слинкует тракт.
// GST_PAD_PROBE_OK для BLOCK-probe оставляет pad заблокированным до снятия probe.
GstPadProbeReturn VideoPipeline::onReceiveBlockProbe(GstPad *, GstPadProbeInfo *, gpointer)
{
    return GST_PAD_PROBE_OK;
}

void VideoPipeline::clearReceiveProbe()
{
    QMutexLocker locker(&receiveProbeMutex_);
    if (receiveProbeId_ != 0 && receiveProbePad_)
        gst_pad_remove_probe(receiveProbePad_, receiveProbeId_);
    receiveProbeId_ = 0;
    receiveProbePad_ = nullptr;
}

// Приём: webrtcbin → depay → parser → decoder → queue → QML-приёмник.
// RED/ULPFEC webrtcbin распаковывает внутри себя, наружу выходит первичный поток.
bool VideoPipeline::buildReceiveChain(GstPad *pad)
{
    // B6: только текущие caps. Фолбэк query_caps отдаёт шаблонные нефиксированные
	// caps: структура 0 — произвольный кодек из списка, функция возвращает true
	// и залипает, делая мёртвым путь notify::caps. Нет caps → false → ждём notify.
	GstCaps *caps = gst_pad_get_current_caps(pad);
	if (!caps || gst_caps_is_empty(caps) || gst_caps_is_any(caps)) {
        if (caps)
            gst_caps_unref(caps);
        return false;
    }
    const GstStructure *structure = gst_caps_get_structure(caps, 0);
    const gchar *encoding = gst_structure_get_string(structure, "encoding-name");
    if (!encoding) {
        gst_caps_unref(caps);
        return false;
    }
    Codec codec = Codec::H264;
    if (!codecFromEncodingName(encoding, codec)) {
        setError(QStringLiteral("Неподдерживаемый кодек: %1").arg(QString::fromUtf8(encoding)));
        gst_caps_unref(caps);
        clearReceiveProbe();
        return true;
    }
    gst_caps_unref(caps);

    GstElement *depay = gst_element_factory_make(depayloadersFor(codec), nullptr);
    GstElement *parser = gst_element_factory_make(parserFor(codec), nullptr);
    QString decoderName;
    GstElement *decoder = makeFirstAvailable(decodersFor(codec), decoderName, decoderFallbackSkip_);
    GstElement *queue = createLeakyQueue();
    GstElement *output = createOutput();
    if (!depay || !parser || !decoder || !queue || !output) {
        const auto unref = [](GstElement *element) {
            if (element)
                gst_object_unref(element);
        };
        unref(depay);
        unref(parser);
        unref(decoder);
        unref(queue);
        unref(output);
        if (error_.isEmpty())
            setError(decoderFallbackSkip_.isEmpty()
                ? QStringLiteral("Не удалось создать приёмный тракт %1")
                      .arg(QLatin1StringView(codecLabel(codec)))
                : QStringLiteral("Приёмный тракт %1: все декодеры отказали (%2)")
                      .arg(QLatin1StringView(codecLabel(codec)),
                           decoderFallbackSkip_.join(QStringLiteral(", "))));
        clearReceiveProbe();
        return true;
    }

    qInfo() << "Приём: кодек" << codecLabel(codec) << ", декодер" << decoderName;

    GstElement *chain[] = { depay, parser, decoder, queue, output };
    for (GstElement *element : chain)
        gst_bin_add(GST_BIN(pipeline_), element);

    int failedLink = 0;
    for (int i = 1; i < 5 && failedLink == 0; ++i) {
        if (!gst_element_link(chain[i - 1], chain[i]))
            failedLink = i;
    }

    GstPad *sinkPad = gst_element_get_static_pad(depay, "sink");
    const GstPadLinkReturn padLinked = gst_pad_link(pad, sinkPad);
    gst_object_unref(sinkPad);

    if (failedLink != 0 || padLinked != GST_PAD_LINK_OK) {
        GstCaps *padCaps = gst_pad_get_current_caps(pad);
        gchar *capsText = padCaps ? gst_caps_to_string(padCaps) : nullptr;
        const QString where =
            failedLink != 0
                ? QStringLiteral("%1 → %2")
                      .arg(QLatin1StringView(GST_ELEMENT_NAME(chain[failedLink - 1])),
                           QLatin1StringView(GST_ELEMENT_NAME(chain[failedLink])))
                : QStringLiteral("webrtcbin → %1 (код %2)")
                      .arg(QLatin1StringView(GST_ELEMENT_NAME(depay)))
                      .arg(static_cast<int>(padLinked));
        setError(QStringLiteral("Не согласовали приёмный тракт: %1; caps пада: %2")
                     .arg(where, QString::fromUtf8(capsText ? capsText : "(нет)")));
        g_free(capsText);
        if (padCaps)
            gst_caps_unref(padCaps);
        teardown();
        return true;
    }

    for (GstElement *element : chain)
        gst_element_sync_state_with_parent(element);
    // B11: запоминаем тракт и декодер для атрибуции ошибок; очистка в teardown.
    receiveChain_ = { depay, parser, decoder, queue, output };
    receiveDecoderName_ = decoderName;
    // Тракт слинкован и в PLAYING — снимаем блокировку, первый буфер идёт в depay.
    clearReceiveProbe();

    setCodecChain(codecChain_ + QStringLiteral(" → %1").arg(decoderName));
    return true;
}

void VideoPipeline::stop()
{
    teardown();
}

void VideoPipeline::teardown([[maybe_unused]] bool keepPortalSession)
{
    busTimer_.stop();
    setPending(false);

#ifdef Q_OS_WIN
    stopWgcHelper();
#endif

#ifdef GROGAR_HAVE_X11
    x11Timer_.stop();
    x11WindowId_ = 0;
    x11Crop_ = nullptr;
#endif

#ifdef GROGAR_HAVE_PORTAL
    if (!keepPortalSession) {
        pendingSourceName_.clear();
        pendingPortalTypes_ = 0;
        portalNodeId_ = 0;
        portal_->close();
        if (portalFd_ >= 0) {
            ::close(portalFd_);
            portalFd_ = -1;
        }
    }
#endif

	if (signaling_) {
		signalingClosing_ = true;
		// Запоздалый disconnected/error старого сокета придёт уже после старта
		// нового пайплайна (signalingClosing_ к тому моменту сброшен) и убьёт его.
		// Отключаем все сигналы старого клиента до закрытия (фикс B24 по AGENTS.md).
		signaling_->disconnect(this);
		signaling_->disconnectFromServer();
		signaling_->deleteLater();
		signaling_ = nullptr;
	}
    // Снять блокировку до set_state(NULL): заблокированный потоковый поток иначе
    // не даст пайплайну остановиться. Сначала запрещаем новые probe из
    // потокового потока (B12), затем снимаем существующий.
    {
        QMutexLocker locker(&receiveProbeMutex_);
        receiveProbeAllowed_ = false;
    }
    clearReceiveProbe();
    if (pendingPad_) {
        g_signal_handlers_disconnect_by_func(pendingPad_,
                                             reinterpret_cast<gpointer>(onPadCapsReady), this);
        gst_object_unref(pendingPad_);
        pendingPad_ = nullptr;
    }
    // B11: указатели на звенья гаснут вместе с bin ниже — обнуляем заранее.
    receiveChain_.clear();
    mainChain_.clear();
    receiveDecoderName_.clear();
    webrtc_ = nullptr;
    signalingConnected_ = false;
    negotiationRequested_ = false;
    negotiationStarted_ = false;
    remoteDescriptionSet_ = false;
    pendingCandidates_.clear();

    if (!pipeline_)
        return;

    gst_element_set_state(pipeline_, GST_STATE_NULL);
    gst_object_unref(pipeline_);
    pipeline_ = nullptr;

    setCurrentSource({});
    setCodecChain({});
    emit activeChanged();
}

// B11: READY-проба не ловит not-negotiated на потоке. Пересоздаём сессию
// целиком, исключив отказавший декодер: rtpjitterbuffer внутри webrtcbin
// останавливает свою задачу на flow-error ("pausing task, reason
// not-negotiated"), пересборка одного приёмного тракта её не возобновит.
// Чёрный список конечен — цикл рестартов ограничен числом декодеров кодека.
void VideoPipeline::restartWithNextDecoder()
{
    qWarning() << "B11: декодер" << receiveDecoderName_
               << "отказал на потоке; пересоздаю сессию без него";
    decoderFallbackSkip_.append(receiveDecoderName_);
    const int row = currentRow_;
    [[maybe_unused]] const QString name = currentSource_;
#ifdef Q_OS_WIN
    const quint64 hwnd = wgcHwnd_;
#endif
#ifdef GROGAR_HAVE_PORTAL
    const quint32 nodeId = portalNodeId_;
    // Портал-сеанс держим открытым: с закрытием сеанса умрёт нода PipeWire,
    // а новый запрос потребует системного диалога.
    teardown(nodeId != 0);
#else
    teardown();
#endif
    setError({});
#ifdef GROGAR_HAVE_PORTAL
    if (nodeId != 0) {
        startPortalSource(nodeId);
        return;
    }
#endif
#ifdef Q_OS_WIN
    if (hwnd != 0) {
        startWgcWindow(hwnd, name);
        return;
    }
#endif
    select(row);
}

void VideoPipeline::pollBus()
{
    if (!pipeline_)
        return;

    GstBus *bus = gst_element_get_bus(pipeline_);
    while (GstMessage *message = gst_bus_pop(bus)) {
        const GstMessageType type = GST_MESSAGE_TYPE(message);
        if (type == GST_MESSAGE_ERROR) {
            GError *error = nullptr;
            gchar *debug = nullptr;
            gst_message_parse_error(message, &error, &debug);
            // debug содержит элемент и причину (например "streaming stopped, reason
            // not-negotiated (-4)") — без неё generic "Internal data stream error" не диагностировать.
            qWarning() << "GStreamer ERROR от" << GST_MESSAGE_SRC_NAME(message) << ":"
                       << (error ? error->message : "неизвестная ошибка")
                       << "| debug:" << (debug ? debug : "(нет)");
            // B11: отказ приёмного тракта (depay/parser/decoder) либо
            // not-negotiated, проброшенный наверх (nicesrc и т.п.), — пробуем
            // следующий декодер. Ошибки основной цепочки (источник/энкодер,
            // B43) фолбэк не запускают.
            GstObject *src = GST_MESSAGE_SRC(message);
            GstElement *srcElement = src && GST_IS_ELEMENT(src) ? GST_ELEMENT(src) : nullptr;
            const int recvIndex = srcElement ? receiveChain_.indexOf(srcElement) : -1;
            const bool receiveFailure =
                !receiveChain_.isEmpty() &&
                ((recvIndex >= 0 && recvIndex <= 2) ||
                 (debug && g_strstr_len(debug, -1, "not-negotiated") &&
                  (srcElement ? !mainChain_.contains(srcElement) : true)));
           
            QString text = QString::fromUtf8(error ? error->message : "неизвестная ошибка");
			#ifdef Q_OS_WIN
            // Причина отказа ipcsrc часто лежит в stderr хелпера, а teardown ниже
            // убивает процесс и теряет её. Вычитываем до закрытия.
            if (wgcProcess_) {
                wgcStderr_ += QString::fromUtf8(wgcProcess_->readAllStandardError());
                const QString helperLog = wgcStderr_.trimmed();
                if (!helperLog.isEmpty()) {
                    qWarning() << "WGC-хелпер stderr:" << helperLog;
                    text += QStringLiteral("\nWGC-хелпер: %1").arg(helperLog);
                }
            }
			#endif
            g_clear_error(&error);
            g_free(debug);
            gst_message_unref(message);
            gst_object_unref(bus);
            // Ошибку публикуем только если это НЕ фолбэк: при рестарте сессии
            // текст стёр бы restartWithNextDecoder, оставив вспышку в UI.
            if (receiveFailure) {
                restartWithNextDecoder();
                return;
            }
            setError(text);
            teardown();
            return;
			
        }
        if (type == GST_MESSAGE_EOS) {
            gst_message_unref(message);
            gst_object_unref(bus);
            teardown();
            return;
        }
        gst_message_unref(message);
    }
    gst_object_unref(bus);
}
