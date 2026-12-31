#pragma once

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QQuickItem>
#include <QRect>
#include <QSize>
#include <QMutex>
#include <QTimer>
#include <QStringList>
#include <QVariantList>
#include <QVector>
#include <gst/gst.h>

#ifdef GROGAR_HAVE_PORTAL
#include "ScreenCastPortal.h"
#endif

#ifdef Q_OS_WIN
class QProcess;
#endif

class SignalingClient;
class VideoSourceModel;

class VideoPipeline : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QQuickItem *videoItem READ videoItem WRITE setVideoItem NOTIFY videoItemChanged)
    Q_PROPERTY(QString currentSource READ currentSource NOTIFY currentSourceChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(bool pending READ pending NOTIFY pendingChanged)
    Q_PROPERTY(QString pendingMessage READ pendingMessage NOTIFY pendingMessageChanged)
    Q_PROPERTY(bool serverEnabled READ serverEnabled WRITE setServerEnabled NOTIFY serverEnabledChanged)
    Q_PROPERTY(QString serverAddress READ serverAddress WRITE setServerAddress NOTIFY serverAddressChanged)
    Q_PROPERTY(QString codecChain READ codecChain NOTIFY codecChainChanged)
    Q_PROPERTY(QString encoderChoice READ encoderChoice WRITE setEncoderChoice NOTIFY encoderChoiceChanged)
	Q_PROPERTY(QVariantList encoderOptions READ encoderOptions CONSTANT)
	Q_PROPERTY(QString resolutionChoice READ resolutionChoice WRITE setResolutionChoice NOTIFY resolutionChoiceChanged)
	Q_PROPERTY(QVariantList resolutionOptions READ resolutionOptions CONSTANT)
	Q_PROPERTY(int bitrateKbps READ bitrateKbps WRITE setBitrateKbps NOTIFY bitrateKbpsChanged)

public:
    explicit VideoPipeline(VideoSourceModel *sources, QObject *parent = nullptr);
    ~VideoPipeline() override;

    QQuickItem *videoItem() const { return videoItem_; }
    void setVideoItem(QQuickItem *item);

    QString currentSource() const { return currentSource_; }
    QString error() const { return error_; }
    bool active() const { return pipeline_ != nullptr; }
    bool pending() const { return pending_; }
    QString pendingMessage() const { return pendingMessage_; }
    bool serverEnabled() const { return serverEnabled_; }
    QString serverAddress() const { return serverAddress_; }
    QString codecChain() const { return codecChain_; }
    QString encoderChoice() const { return encoderChoice_; }
    QVariantList encoderOptions() const { return encoderOptions_; }
	void setEncoderChoice(const QString &value);
	QString resolutionChoice() const { return resolutionChoice_; }
	void setResolutionChoice(const QString &value);
	QVariantList resolutionOptions() const { return resolutionOptions_; }
	int bitrateKbps() const { return bitrateKbps_; }
	void setBitrateKbps(int value);
    void setServerAddress(const QString &value);

    Q_INVOKABLE void select(int row);
    Q_INVOKABLE void stop();

signals:
    void videoItemChanged();
    void currentSourceChanged();
    void errorChanged();
    void activeChanged();
    void pendingChanged();
    void pendingMessageChanged();
    void serverEnabledChanged();
    void serverAddressChanged();
    void codecChainChanged();
    void encoderChoiceChanged();
	void resolutionChoiceChanged();
	void bitrateKbpsChanged();

private:
    void teardown(bool keepPortalSession = false);
    void pollBus();
    // B11: пересоздание сессии со следующим декодером при отказе приёмного тракта.
    void restartWithNextDecoder();
#ifdef GROGAR_HAVE_PORTAL
    void startPortalSource(quint32 nodeId);
#endif
    void setError(const QString &text);
    void setCurrentSource(const QString &text);
    void setPending(bool value);
    void setServerEnabled(bool value);
    void setCodecChain(const QString &text);
    void setPendingMessage(const QString &text);
    void startWithSource(GstElement *source, const QString &name, quint32 x11Window = 0);
    GstElement *createOutput();
    GstElement *createLeakyQueue();
    QVector<GstElement *> createServerStages();
    void connectSignaling();
    void createOfferIfReady();
    void handleAnswer(const QString &sdp);
    void handleRemoteCandidate(const QString &candidate, uint mlineIndex);
    void handleWebrtcPad(GstPad *pad);
    bool buildReceiveChain(GstPad *pad);
    void clearReceiveProbe();

#ifdef Q_OS_WIN
    void startWgcWindow(quint64 hwnd, const QString &name);
    void onWgcReady();
    void stopWgcHelper();
    void pollWgcWindow();
#endif

#ifdef GROGAR_HAVE_X11
    void pollX11Window();
    void applyX11Crop(const QRect &geometry);
#endif

    static void onNegotiationNeeded(GstElement *webrtc, gpointer userData);
    static void onIceCandidate(GstElement *webrtc, guint mlineIndex, gchar *candidate,
                               gpointer userData);
    static void onPadAdded(GstElement *webrtc, GstPad *pad, gpointer userData);
    static void onPadCapsReady(GstPad *pad, GParamSpec *spec, gpointer userData);
	static GstPadProbeReturn onReceiveBlockProbe(GstPad *pad, GstPadProbeInfo *info,
											  gpointer userData);
	// B43: правка результата CAPS-запроса, уходящего в pipewiresrc.
	static GstPadProbeReturn onSourceCapsQuery(GstPad *pad, GstPadProbeInfo *info,
											gpointer userData);
    static void onOfferCreated(GstPromise *promise, gpointer userData);

    VideoSourceModel *sources_ = nullptr;
    QPointer<QQuickItem> videoItem_;
    GstElement *pipeline_ = nullptr;
    QTimer busTimer_;
    QString currentSource_;
    QString error_;
    QString codecChain_;
    QString pendingMessage_;
    QString pendingSourceName_;
    QString encoderChoice_ = QStringLiteral("auto");
	QString resolutionChoice_ = QStringLiteral("auto");
	QVariantList resolutionOptions_;
	int bitrateKbps_ = 0; // 0 = авто: эвристика от разрешения (см. autoBitrateKbps)
    QString serverAddress_ = QStringLiteral("ws://spiel.crabdance.com:8000");
    QVariantList encoderOptions_;
    bool pending_ = false;
    bool serverEnabled_ = false;
    int currentRow_ = -1;

    SignalingClient *signaling_ = nullptr;
    GstElement *webrtc_ = nullptr;
    GstPad *pendingPad_ = nullptr;
    // B11: атрибуция ошибок с bus. Элементы принадлежат bin, ссылок не держим;
    // векторы очищаются в teardown до уничтожения пайплайна.
    QVector<GstElement *> receiveChain_; // depay, parser, decoder, queue, output
    QVector<GstElement *> mainChain_;    // источник → … → webrtcbin/приёмник
    QString receiveDecoderName_;
    // Отказавшие на потоке декодеры не выбираем до конца процесса.
    QStringList decoderFallbackSkip_;
     // B12: поля пишутся из потокового потока (onPadAdded) и читаются/обнуляются
 // из main-thread (clearReceiveProbe) — доступ только под receiveProbeMutex_.
 // receiveProbeAllowed_ = false на время teardown: запрещает установку probe
 // после очистки (иначе висячий receiveProbePad_ и блокировка при set_state(NULL)).
 QMutex receiveProbeMutex_;
 bool receiveProbeAllowed_ = true;
 GstPad *receiveProbePad_ = nullptr;
 gulong receiveProbeId_ = 0;
    bool signalingConnected_ = false;
    bool signalingClosing_ = false;
    bool negotiationRequested_ = false;
    bool negotiationStarted_ = false;
    bool remoteDescriptionSet_ = false;
    QVector<QPair<uint, QString>> pendingCandidates_;

#ifdef GROGAR_HAVE_PORTAL
    ScreenCastPortal *portal_ = nullptr;
    quint32 pendingPortalTypes_ = 0;
    quint32 portalNodeId_ = 0; // B11: рестарт сессии без системного диалога
    int portalFd_ = -1;
#endif

#ifdef Q_OS_WIN
    QProcess *wgcProcess_ = nullptr;
    QString wgcPipeName_;
    QString wgcStderr_;
    // B35: остаток неполной строки stdout хелпера между чанками.
    QByteArray wgcStdout_;
    QTimer wgcWindowTimer_;
    quint64 wgcHwnd_ = 0;
    int wgcCounter_ = 0;
#endif

#ifdef GROGAR_HAVE_X11
    QTimer x11Timer_;
    quint32 x11WindowId_ = 0;
    // Принадлежит bin пайплайна, отдельного unref не требует.
    GstElement *x11Crop_ = nullptr;
    QRect x11Geometry_;
    QSize x11RootSize_;
#endif
};
