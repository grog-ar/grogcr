#include "VideoPipeline.h"
#include "VideoSourceModel.h"

#include <QVariantMap>
#include <span>

#ifdef Q_OS_WIN
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QProcess>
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

// Элемент может быть зарегистрирован, но не работать без драйвера: переход в READY это отсекает.
GstElement *makeFirstAvailable(std::span<const char *const> factories, QString &chosen)
{
    for (const char *factory : factories) {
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

    connect(&busTimer_, &QTimer::timeout, this, &VideoPipeline::pollBus);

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

void VideoPipeline::setVideoItem(QQuickItem *item)
{
    if (videoItem_ == item)
        return;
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

void VideoPipeline::setCodecEnabled(bool value)
{
    if (codecEnabled_ == value)
        return;
    codecEnabled_ = value;
    emit codecEnabledChanged();

    // Состав звеньев меняется, поэтому пайплайн пересоздаётся целиком.
    if (active() && currentRow_ >= 0)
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

    // Как и смена режима кодека, смена кодировщика пересоздаёт пайплайн целиком.
    if (active() && currentRow_ >= 0)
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
    wgcPipeName_ = QStringLiteral("\\\\.\\pipe\\grogar-wgc-%1-%2")
                       .arg(QCoreApplication::applicationPid())
                       .arg(++wgcCounter_);
    setPendingMessage(QStringLiteral("Запуск захвата окна…"));
    setPending(true);

    wgcProcess_ = new QProcess(this);
    wgcProcess_->setProgram(helperPath);
    wgcProcess_->setArguments({ QString::number(hwnd), wgcPipeName_,
                                QString::number(QCoreApplication::applicationPid()) });

    connect(wgcProcess_, &QProcess::readyReadStandardOutput, this, [this] {
        if (wgcProcess_ && wgcProcess_->readAllStandardOutput().contains("READY"))
            onWgcReady();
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

    GstElement *sink = gst_element_factory_make(kSinkFactory, nullptr);
    if (!sink) {
        discard();
        setError(QStringLiteral("Не удалось создать %1").arg(QLatin1StringView(kSinkFactory)));
        return;
    }
    g_object_set(sink, "widget", videoItem_.data(), "force-aspect-ratio", TRUE, nullptr);

    GstElement *output = sink;
#ifndef Q_OS_WIN
    // qml6glsink принимает только GLMemory, glsinkbin добавляет glupload/glcolorconvert.
    output = gst_element_factory_make("glsinkbin", nullptr);
    if (!output) {
        gst_object_unref(sink);
        discard();
        setError(QStringLiteral("Не удалось создать glsinkbin"));
        return;
    }
    g_object_set(output, "sink", sink, nullptr);
    gst_object_unref(sink);
#endif

#ifdef GROGAR_HAVE_X11
    if (x11Window != 0) {
        GstElement *crop = gst_element_factory_make("videocrop", nullptr);
        if (!crop) {
            gst_object_unref(output);
            discard();
            setError(QStringLiteral("Не удалось создать videocrop"));
            return;
        }
        const QRect geometry = X11Capture::windowGeometry(x11Window);
        if (!geometry.isValid()) {
            gst_object_unref(crop);
            gst_object_unref(output);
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

    if (codecEnabled_) {
        const QVector<GstElement *> codec = createCodecStages();
        if (codec.isEmpty()) {
            gst_object_unref(output);
            discard();
            return;
        }
        chain.append(codec);
    }

    GstElement *queue = gst_element_factory_make("queue", nullptr);
    if (!queue) {
        gst_object_unref(output);
        discard();
        setError(QStringLiteral("Не удалось создать очередь"));
        return;
    }
    // Живой источник без очереди даёт basesink warning о нехватке буферизации
    // под processing deadline; leaky=downstream сбрасывает устаревшие кадры.
    g_object_set(queue,
                 "max-size-buffers", 3u,
                 "max-size-bytes", 0u,
                 "max-size-time", static_cast<guint64>(0),
                 "leaky", 2,
                 nullptr);

    chain.append(queue);
    chain.append(output);

    pipeline_ = gst_pipeline_new("grogar-preview");
    for (GstElement *element : chain)
        gst_bin_add(GST_BIN(pipeline_), element);

    for (qsizetype i = 1; i < chain.size(); ++i) {
        if (!gst_element_link(chain[i - 1], chain[i])) {
            setError(QStringLiteral("Не согласовали формат: %1 → %2")
                         .arg(QLatin1StringView(GST_ELEMENT_NAME(chain[i - 1])),
                              QLatin1StringView(GST_ELEMENT_NAME(chain[i]))));
            teardown();
            return;
        }
    }

    if (gst_element_set_state(pipeline_, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
        setError(QStringLiteral("Не удалось запустить пайплайн"));
        teardown();
        return;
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

// Звенья кодека: приведение к системной памяти → encoder → parser → decoder.
// Между encoder и decoder позже встанет транспорт (RTP через webrtcbin).
// Отправитель выбирает кодировщик (авто или вручную), получатель декодирует тем, что есть.
QVector<GstElement *> VideoPipeline::createCodecStages()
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

    QString decoderName;
    GstElement *decoder = makeFirstAvailable(decodersFor(entry->codec), decoderName);
    if (!decoder) {
        discard();
        setError(QStringLiteral("Нет доступного декодировщика %1")
                     .arg(QLatin1StringView(codecLabel(entry->codec))));
        return {};
    }
    stages.append(decoder);

    if (encoderName == QLatin1StringView("x264enc") || encoderName == QLatin1StringView("x265enc")) {
        gst_util_set_object_arg(G_OBJECT(encoder), "tune", "zerolatency");
        gst_util_set_object_arg(G_OBJECT(encoder), "speed-preset", "ultrafast");
    } else if (encoderName == QLatin1StringView("openh264enc")) {
        // У openh264enc bitrate в бит/с, а значение по умолчанию рассчитано на 320×240.
        g_object_set(encoder, "bitrate", 4000000u, nullptr);
    }

    setCodecChain(QStringLiteral("%1 · %2 → %3")
                      .arg(QLatin1StringView(codecLabel(entry->codec)), encoderName, decoderName));
    return stages;
}

void VideoPipeline::stop()
{
    teardown();
}

void VideoPipeline::teardown()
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
    pendingSourceName_.clear();
    pendingPortalTypes_ = 0;
    portal_->close();
    if (portalFd_ >= 0) {
        ::close(portalFd_);
        portalFd_ = -1;
    }
#endif

    if (!pipeline_)
        return;

    gst_element_set_state(pipeline_, GST_STATE_NULL);
    gst_object_unref(pipeline_);
    pipeline_ = nullptr;

    setCurrentSource({});
    setCodecChain({});
    emit activeChanged();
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
            setError(QString::fromUtf8(error ? error->message : "неизвестная ошибка"));
            g_clear_error(&error);
            g_free(debug);
            gst_message_unref(message);
            gst_object_unref(bus);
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
