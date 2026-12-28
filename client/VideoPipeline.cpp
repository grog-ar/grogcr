#include "VideoPipeline.h"
#include "VideoSourceModel.h"

#include <cstddef>

#ifdef GROGAR_HAVE_PORTAL
#include <unistd.h>
#endif

namespace {

#ifdef Q_OS_WIN
constexpr const char *kSinkFactory = "qml6d3d11sink";
#else
constexpr const char *kSinkFactory = "qml6glsink";
#endif

// Порядок = предпочтение: аппаратные кодировщики, затем программный фолбэк.
#ifdef Q_OS_WIN
constexpr const char *kEncoders[] = { "nvd3d11h264enc", "nvautogpuh264enc", "mfh264enc",
                                      "qsvh264enc", "amfh264enc", "x264enc", "openh264enc" };
constexpr const char *kDecoders[] = { "d3d11h264dec", "qsvh264dec", "avdec_h264", "openh264dec" };
#else
constexpr const char *kEncoders[] = { "vah264enc", "nvautogpuh264enc", "nvh264enc",
                                      "qsvh264enc", "x264enc", "openh264enc" };
constexpr const char *kDecoders[] = { "vah264dec", "nvh264dec", "qsvh264dec",
                                      "avdec_h264", "openh264dec" };
#endif

// Элемент может быть зарегистрирован, но не работать без драйвера: переход в READY это отсекает.
template <std::size_t N>
GstElement *makeFirstAvailable(const char *const (&factories)[N], QString &chosen)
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

    connect(&busTimer_, &QTimer::timeout, this, &VideoPipeline::pollBus);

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
    if (sources_->isPortalScreen(row)) {
        pendingSourceName_ = sources_->nameAt(row);
        setPending(true);
        portal_->start();
        return;
    }
#endif

    startWithSource(sources_->createElement(row), sources_->nameAt(row));
}

void VideoPipeline::startWithSource(GstElement *source, const QString &name)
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
}

// Звенья кодека: приведение к системной памяти → encoder → h264parse → decoder.
// Между encoder и decoder позже встанет транспорт (RTP через webrtcbin).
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

    QString encoderName;
    GstElement *encoder = makeFirstAvailable(kEncoders, encoderName);
    if (!encoder) {
        discard();
        setError(QStringLiteral("Нет доступного кодировщика H.264"));
        return {};
    }
    stages.append(encoder);

    GstElement *parser = gst_element_factory_make("h264parse", nullptr);
    if (!parser) {
        discard();
        setError(QStringLiteral("Не удалось создать h264parse"));
        return {};
    }
    // SPS/PPS перед каждым ключевым кадром: получатель, подключившийся позже
    // потока, должен суметь начать декодирование с произвольного IDR.
    g_object_set(parser, "config-interval", -1, nullptr);
    stages.append(parser);

    QString decoderName;
    GstElement *decoder = makeFirstAvailable(kDecoders, decoderName);
    if (!decoder) {
        discard();
        setError(QStringLiteral("Нет доступного декодировщика H.264"));
        return {};
    }
    stages.append(decoder);

    if (encoderName == QLatin1StringView("x264enc")) {
        gst_util_set_object_arg(G_OBJECT(encoder), "tune", "zerolatency");
        gst_util_set_object_arg(G_OBJECT(encoder), "speed-preset", "ultrafast");
    } else if (encoderName == QLatin1StringView("openh264enc")) {
        // У openh264enc bitrate в бит/с, а значение по умолчанию рассчитано на 320×240.
        g_object_set(encoder, "bitrate", 4000000u, nullptr);
    }

    setCodecChain(QStringLiteral("%1 → %2").arg(encoderName, decoderName));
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

#ifdef GROGAR_HAVE_PORTAL
    pendingSourceName_.clear();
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
