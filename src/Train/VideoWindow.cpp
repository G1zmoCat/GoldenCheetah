/*
* Copyright (c) 2009 Mark Liversedge (liversedge@gmail.com)
*               2015 Vianney Boyer   (vlcvboyer@gmail.com)
*
* This program is free software; you can redistribute it and/or modify it
* under the terms of the GNU General Public License as published by the Free
* Software Foundation; either version 2 of the License, or (at your option)
* any later version.
*
* This program is distributed in the hope that it will be useful, but WITHOUT
* ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
* FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
* more details.
*
* You should have received a copy of the GNU General Public License along
* with this program; if not, write to the Free Software Foundation, Inc., 51
* Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
*/

#include <QGraphicsPathItem>
#include <QtGlobal>
#include "VideoWindow.h"
#include "Context.h"
#include "Athlete.h"
#include "RideItem.h"
#include "RideFile.h"
#include "MeterWidget.h"
#include "VideoLayoutParser.h"
#include "HelpWhatsThis.h"
#include "MainWindow.h"
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QLineEdit>
#include <QScreen>

#if defined(GC_VIDEO_QT6)
#include <QMediaMetaData>
#endif

class Lock
{
    QRecursiveMutex& mutex;
public:
    Lock(QRecursiveMutex& m) : mutex(m) { mutex.lock(); }
    ~Lock() { mutex.unlock(); }
};

VideoWindow::VideoWindow(Context *context)  :
    GcChartWindow(context), context(context), m_MediaChanged(false), container(nullptr), layoutSelector(NULL),
    climbedMeters(0.0), lastClimbAltitude(0.0), lastClimbAltitudeValid(false),
    cotacolTotal(0.0), cotacolErgFile(nullptr)
{
    HelpWhatsThis *helpContents = new HelpWhatsThis(this);
    this->setWhatsThis(helpContents->getWhatsThisText(HelpWhatsThis::ChartTrain_VideoPlayer));

    QWidget *c = NULL;
    setProperty("color", QColor(Qt::black));

    QHBoxLayout *layout = new QHBoxLayout();
    setChartLayout(layout);
    videoBox = layout;

    videoSyncDistanceAdjustFactor = 1.;
    videoSyncTimeAdjustFactor = 1.;

    curPosition = 1;

    state = PlaybackState::None;

    init = true; // assume initialisation was ok ...

#ifdef GC_VIDEO_VLC
    //
    // USE VLC VIDEOPLAYER
    //

#ifdef Q_OS_MAC
    QString VLC_PLUGIN_PATH = QProcessEnvironment::systemEnvironment().value("VLC_PLUGIN_PATH", "");
    if (VLC_PLUGIN_PATH.isEmpty()) qputenv("VLC_PLUGIN_PATH", QString(QCoreApplication::applicationDirPath() + "/../Frameworks/plugins").toUtf8());
#endif

    // config parameters to libvlc
    const char * const vlc_args[] = {
                    "-I", "dummy", /* Don't use any interface */
                    "--ignore-config", /* Don't use VLC's config */
                    "--disable-screensaver", /* disable screensaver during playback */
#ifdef Q_OS_LINUX
                    "--no-xlib", // avoid xlib thread error messages
#endif
                    //"--verbose=-1", // -1 = no output at all
                    //"--quiet"
                };

    /* Load the VLC engine */
    inst = libvlc_new(sizeof(vlc_args) / sizeof(vlc_args[0]), vlc_args);

    /* Create a new item */
    if (inst) { // if vlc doesn't initialise don't even try!

        m = NULL;

        /* Create a media player playing environement */
        mp = libvlc_media_player_new (inst);

        container = new QWidget(this);
        layout->addWidget(container);

#if defined(WIN32)
        libvlc_media_player_set_hwnd (mp, (HWND)(container->winId()));
#elif defined(Q_OS_MAC)
        libvlc_media_player_set_nsobject (mp, (void*)(container->winId()));
#elif defined(Q_OS_LINUX)
        libvlc_media_player_set_xwindow (mp, container->winId());
#endif

    } else {
        // something went wrong !
        init = false;
    }
#endif

#if defined(GC_VIDEO_QT6)
    // USE QT VIDEO PLAYER
    wd = new QVideoWidget(this);
    wd->show();

    mp = new QMediaPlayer(this);
    mp->setVideoOutput(wd);

#if defined(GC_VIDEO_QT6)
    mp->setAudioOutput(new QAudioOutput);
#endif
    container = wd;
    layout->addWidget(container);
    // fill the chart with the picture (cropping edges if needed) so overlays sit on the video
    wd->setAspectRatioMode(Qt::KeepAspectRatioByExpanding);

    // Double-click the video to show it full screen (like TTS4), Esc or double-click again to return
    wd->setToolTip(tr("Double-click for full screen video, Esc to return"));
    // QVideoWidget draws through a native child window, so mouse and key events
    // never reach wd itself: watch them application wide instead.
    qApp->installEventFilter(this);
#endif

#if defined(GC_VIDEO_QT6) || defined (GC_VIDEO_VLC) && (defined(WIN32) || defined(Q_OS_LINUX))
    if (init) {
    // Read the video layouts just to list the names for the layout selector
        readVideoLayout(-1);

        // Create the layout selector form
        c = new QWidget(this);
        HelpWhatsThis *helpConfig = new HelpWhatsThis(c);
        c->setWhatsThis(helpConfig->getWhatsThisText(HelpWhatsThis::ChartTrain_VideoPlayer));
        c->setContentsMargins(0,0,0,0);
        QVBoxLayout *cl = new QVBoxLayout(c);
        QFormLayout *controlsLayout = new QFormLayout();
        controlsLayout->setSpacing(0);
        controlsLayout->setContentsMargins(5,5,5,5);
        cl->addLayout(controlsLayout);
        QLabel *layoutLabel = new QLabel(tr("Meters layout"), this);
        layoutLabel->setAutoFillBackground(true);
        layoutSelector = new QComboBox(this);

        for(int i = 0; i < layoutNames.length(); i++) {
            layoutSelector->addItem(layoutNames[i], i);
        }
        controlsLayout->addRow(layoutLabel, layoutSelector);
        QPushButton *resetLayoutBtn = new QPushButton(tr("Reset Meters layout to default"), this);
        resetLayoutBtn->setAutoDefault(false);
        cl->addWidget(resetLayoutBtn);
#if defined(GC_VIDEO_QT6)
        QPushButton *fullScreenBtn = new QPushButton(tr("Full screen video (or double-click the video)"), this);
        fullScreenBtn->setAutoDefault(false);
        cl->addWidget(fullScreenBtn);
        connect(fullScreenBtn, SIGNAL(clicked()), this, SLOT(toggleVideoFullScreen()));
#endif

        connect(context, SIGNAL(configChanged(qint32)), this, SLOT(layoutChanged()));
        connect(layoutSelector, SIGNAL(currentIndexChanged(int)), this, SLOT(layoutChanged()));
        connect(resetLayoutBtn, SIGNAL(clicked()), this, SLOT(resetLayout()));

        // Instantiate a layout as initial default
        layoutChanged();
    }
#endif

    setControls(c);

    if (init) {
        // get updates..
        connect(context, SIGNAL(telemetryUpdate(RealtimeData)), this, SLOT(telemetryUpdate(RealtimeData)));
        connect(context, SIGNAL(stop()), this, SLOT(stopPlayback()));
        connect(context, SIGNAL(start()), this, SLOT(startPlayback()));
        connect(context, SIGNAL(pause()), this, SLOT(pausePlayback()));
        connect(context, SIGNAL(seek(long)), this, SLOT(seekPlayback(long)));
        connect(context, SIGNAL(unpause()), this, SLOT(resumePlayback()));
        connect(context, SIGNAL(mediaSelected(QString)), this, SLOT(mediaSelected(QString)));

        // The video file may have been already selected
        mediaSelected(context->videoFilename);
        // We may add a video player while training is already running!
        if(context->isRunning) startPlayback();
    }
}

VideoWindow::~VideoWindow()
{
    if (!init) return; // we didn't initialise properly so all bets are off

#if defined(GC_VIDEO_QT6)
    if (fsWindow) { wd->setParent(this); delete fsWindow; fsWindow = nullptr; }
#endif

    stopPlayback();

#ifdef GC_VIDEO_VLC
    // VLC

    /* No need to keep the media now */
    if (m) {
        libvlc_media_t* capture_m = this->m;
        vlcDispatch.AsyncCall([capture_m]() {libvlc_media_release(capture_m); });
    }

    /* nor the player */
    libvlc_media_player_t* capture_mp = this->mp;
    vlcDispatch.AsyncCall([capture_mp]() {libvlc_media_player_release(capture_mp); });

    // unload vlc
    libvlc_instance_t* capture_inst = this->inst;
    vlcDispatch.AsyncCall([capture_inst]() {libvlc_release(capture_inst); });

    vlcDispatch.Drain();
    
    delete container;
#endif

#if defined(GC_VIDEO_QT6)
    // QT MEDIA
    delete mp;
    delete wd;
#endif
}

// Note: This method should only be called under state lock.
bool VideoWindow::hasActiveVideo() const
{
    if (state == PlaybackState::None)
        return false;

#ifdef GC_VIDEO_VLC
    libvlc_media_player_t* capture_mp = this->mp;
    switch (vlcDispatch.SyncCall<libvlc_state_t>([capture_mp]() {return libvlc_media_player_get_state(capture_mp);})) {
    case libvlc_Playing:
    case libvlc_Paused:
        return true;
    default:
        break; // needed for compiler warning
    }
#endif
#ifdef GC_VIDEO_QT6
    if (mp->playbackState() != QMediaPlayer::StoppedState)
        return true;
#endif

    return false;
}

void VideoWindow::layoutChanged()
{
    readVideoLayout(videoLayout());
}

void VideoWindow::resetLayout()
{
    readVideoLayout(-1, true);
    layoutSelector->clear();
    for(int i = 0; i < layoutNames.length(); i++) {
        layoutSelector->addItem(layoutNames[i], i);
    }
}

void VideoWindow::readVideoLayout(int pos, bool useDefault)
{
    // Video Overlays Initialization: if video config file is not present
    // copy a default one to be used as a model by the user.
    // An empty video-layout.xml file disables video overlays
    QString filename = context->athlete->home->config().canonicalPath() + "/" + "video-layout.xml";
    QFile file(filename);
    if (useDefault) file.remove();

    // An athlete's copy made by an older GoldenCheetah lacks the newer layouts
    // (stats box, see-through, outline profile): keep it as a backup and use the new one.
    if (file.exists() && file.open(QIODevice::ReadOnly)) {
        bool old = !file.readAll().contains("gc-rlv-layouts v8");
        file.close();
        if (old) {
            QString backup = filename + ".bak";
            QFile::remove(backup);
            file.rename(backup);
            file.setFileName(filename);
        }
    }
    if (!file.exists())
    {
        file.setFileName(":/xml/video-layout.xml");
        file.copy(filename);
        QFile::setPermissions(filename, QFileDevice::ReadUser|QFileDevice::WriteUser);
    }
    if (file.exists())
    {
        // clean previous layout
        foreach(MeterWidget* p_meterWidget, m_metersWidget)
        {
            m_metersWidget.removeAll(p_meterWidget);
            p_meterWidget->deleteLater();
        }
        layoutNames.clear();

        VideoLayoutParser handler(&m_metersWidget, &layoutNames, container, context);
        QXmlInputSource source(&file);
        QXmlSimpleReader reader;
        handler.layoutPositionSelected = pos;
        reader.setContentHandler(&handler);
        reader.parse(source);
    }
    else
    {
        qDebug() << qPrintable(QString("file" + filename + " (video layout XML file) not found"));
    }
}

// Meters keep showing live speed and power while a ride is paused, so without a
// sign a paused ride looks like a frozen video (full screen hides the play button).
class PausedMeterWidget : public TextMeterWidget
{
  public:
    explicit PausedMeterWidget(QWidget *video) : TextMeterWidget("Paused", video)
    {
        m_VideoContainer = video;
        m_MainColor = QColor(255,255,255,255);
        m_OutlineColor = QColor(0,0,0,220);
        m_MainFont.setBold(true);
        m_AltFont.setBold(true);
        alignment = Qt::AlignHCenter;
        textWidth = 0;
        Text = QObject::tr("PAUSED");
        AltText = QObject::tr("  pedal to go on");
        SetRelativeSize(50.0, 12.0);
        SetRelativePos(50.0, 40.0);
    }
};

void VideoWindow::updatePausedLabel(bool rebuild)
{
    if (!container) return;

    const bool show = (state == PlaybackState::Paused) && isVisible();
    if (pausedLabel && (rebuild || !show)) {
        pausedLabel->hide();
        pausedLabel->deleteLater();
        pausedLabel = nullptr;
    }
    if (!show) return;

    if (!pausedLabel) pausedLabel = new PausedMeterWidget(container);
    pausedLabel->AdjustSizePos();
    pausedLabel->show();
    pausedLabel->raise();
}

void VideoWindow::showMeters()
{
    foreach(MeterWidget* p_meterWidget , m_metersWidget)
    {
        p_meterWidget->setWindowOpacity(1); // Show the widget
        p_meterWidget->AdjustSizePos();
        p_meterWidget->update();
        p_meterWidget->raise();
        if (isVisible() && !(profileHidden && (dynamic_cast<ElevationMeterWidget*>(p_meterWidget) || dynamic_cast<ElevationZoomedMeterWidget*>(p_meterWidget))))
            p_meterWidget->show();
        p_meterWidget->startPlayback(context);
    }
    prevPosition = mapToGlobal(pos());
}

void VideoWindow::resizeEvent(QResizeEvent * )
{
    Lock lock(stateLock);
    if (!hasActiveVideo())
        return;

    foreach(MeterWidget* p_meterWidget , m_metersWidget)
        p_meterWidget->AdjustSizePos();
    if (pausedLabel) pausedLabel->AdjustSizePos();
    prevPosition = mapToGlobal(pos());
}

void VideoWindow::toggleVideoFullScreen()
{
#if defined(GC_VIDEO_QT6)
    if (!wd) return;

    if (!fsWindow) {
        // Move the video into its own borderless window covering the whole screen
        // GoldenCheetah is on (no title, sidebars or control bar), like TTS4.
        QScreen *screen = window()->screen();
        fsWindow = new QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint);
        fsWindow->setAttribute(Qt::WA_DeleteOnClose, false);
        fsWindow->setWindowTitle(tr("GoldenCheetah video"));
        fsWindow->setStyleSheet("background-color: black;");
        fsWindow->setCursor(Qt::BlankCursor);
        QVBoxLayout *l = new QVBoxLayout(fsWindow);
        l->setContentsMargins(0,0,0,0);
        l->setSpacing(0);
        videoBox->removeWidget(wd);
        wd->setParent(fsWindow);
        l->addWidget(wd);
        // fill the whole screen (cropping the edges if needed), no black bars
        wd->setAspectRatioMode(Qt::KeepAspectRatioByExpanding);
        if (screen) fsWindow->setGeometry(screen->geometry());
        wd->show();
        fsWindow->showFullScreen();
        fsWindow->raise();
        fsWindow->activateWindow();
        fsWindow->setFocus();
    } else {
        // Put the video back into the chart
        QWidget *old = fsWindow;
        fsWindow = nullptr;
        old->layout()->removeWidget(wd);
        wd->setParent(this);
        videoBox->addWidget(wd);
        wd->setAspectRatioMode(Qt::KeepAspectRatioByExpanding);
        wd->show();
        old->hide();
        old->deleteLater();
        window()->activateWindow();
    }
    videoFullScreenChanged();
#endif
}

void VideoWindow::videoFullScreenChanged()
{
    // The video moved to or from the full screen window: once it has its new size,
    // rebuild the overlay meters on top of it so they sit over the picture.
    QTimer::singleShot(300, this, [this]() {
        Lock lock(stateLock);
        readVideoLayout(videoLayout());
        if (state == PlaybackState::Playing || state == PlaybackState::Paused) showMeters();
        foreach(MeterWidget* p_meterWidget , m_metersWidget) p_meterWidget->raise();
        updatePausedLabel(true);
        prevPosition = mapToGlobal(pos());
    });
}

bool VideoWindow::eventFilter(QObject *obj, QEvent *event)
{
#if defined(GC_VIDEO_QT6)
    static bool forwarding = false;
    if (wd && !forwarding) {
        const QEvent::Type t = event->type();

        // Double-click anywhere on the video toggles full screen
        if (t == QEvent::MouseButtonDblClick && wd->isVisible() && (fsWindow || isVisible())) {
            QMouseEvent *me = static_cast<QMouseEvent*>(event);
            QRect videoRect(wd->mapToGlobal(QPoint(0,0)), wd->size());
            if (videoRect.contains(me->globalPosition().toPoint())) {
                toggleVideoFullScreen();
                return true;
            }
        }

        // F11 while a video is showing makes the video full screen (instead of the whole GoldenCheetah window)
        bool videoShowing = fsWindow || (isVisible() && wd->isVisible() && state != PlaybackState::None);
        if ((t == QEvent::ShortcutOverride || t == QEvent::KeyPress) && videoShowing) {
            QKeyEvent *keyEvent = static_cast<QKeyEvent*>(event);
            int key = keyEvent->key();
            bool exitKey = fsWindow && key == Qt::Key_Escape;
            if (key == Qt::Key_F11 || exitKey) {
                if (t == QEvent::ShortcutOverride) {
                    // stop the menu's F11 shortcut, we handle the key press below
                    event->accept();
                    return true;
                }
                // Esc must not reach the train sidebar, where it stops the workout
                toggleVideoFullScreen();
                return true;
            }
            // P, 3 or Page Down (as in TTS4) shows or hides the route profile
            if (t == QEvent::KeyPress && (key == Qt::Key_P || key == Qt::Key_3 || key == Qt::Key_PageDown) && (keyEvent->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier
                && !qobject_cast<QLineEdit*>(QApplication::focusWidget())
                && !qobject_cast<QTextEdit*>(QApplication::focusWidget())
                && !qobject_cast<QPlainTextEdit*>(QApplication::focusWidget())) {
                profileHidden = !profileHidden;
                foreach(MeterWidget* p_meterWidget , m_metersWidget) {
                    if (dynamic_cast<ElevationMeterWidget*>(p_meterWidget) || dynamic_cast<ElevationZoomedMeterWidget*>(p_meterWidget)) {
                        if (profileHidden) p_meterWidget->hide(); else p_meterWidget->show();
                    }
                }
                return true;
            }
            // while full screen, pass other keys (e.g. Space to pause) on to the main window as usual
            if (t == QEvent::KeyPress && fsWindow && context->mainWindow && obj != context->mainWindow) {
                forwarding = true;
                QCoreApplication::sendEvent(context->mainWindow, event);
                forwarding = false;
                return true;
            }
        }
    }
#endif
    return GcChartWindow::eventFilter(obj, event);
}

void VideoWindow::resetClimbing()
{
    climbedMeters = 0.0;
    lastClimbAltitude = 0.0;
    lastClimbAltitudeValid = false;
}

// Cotacol-style climb points for the loaded route. Tacx's exact TTS4 algorithm is not
// public; this uses the widely quoted approximation
//   sum_i [ l_i * p_i^2 / 10 + 4 * (p_i / P) * (l_i / L) * p_i ]
// with l_i the segment length (km) and p_i its gradient (%), over the uphill
// 100 m segments of the route, L their total length and P their average gradient.
void VideoWindow::computeCotacol()
{
    ErgFile *ergFile = context->currentErgFile();
    cotacolErgFile = ergFile;
    cotacolSegments.clear();
    cotacolTotal = 0.0;
    if (!ergFile || ergFile->Points.size() < 2) return;
    if (ergFile->mode() == ErgFileFormat::erg || ergFile->mode() == ErgFileFormat::mrc) return;

    const QList<ErgFilePoint> &pts = ergFile->Points;
    auto altitudeAt = [&pts](double x) {
        if (x <= pts.first().x) return pts.first().y;
        if (x >= pts.last().x) return pts.last().y;
        int lo = 0, hi = pts.size() - 1;
        while (hi - lo > 1) { int mid = (lo + hi) / 2; if (pts[mid].x <= x) lo = mid; else hi = mid; }
        double dx = pts[hi].x - pts[lo].x;
        if (dx <= 0) return pts[lo].y;
        return pts[lo].y + (pts[hi].y - pts[lo].y) * (x - pts[lo].x) / dx;
    };

    const double step = 100.0; // meters
    double start = pts.first().x, end = pts.last().x;
    struct Seg { double startKm, lenKm, grade; };
    QList<Seg> up;
    for (double x = start; x < end; x += step) {
        double x2 = qMin(x + step, end);
        double len = x2 - x;
        if (len < 1.0) break;
        double grade = 100.0 * (altitudeAt(x2) - altitudeAt(x)) / len;
        if (grade > 0.0) up.append({ x / 1000.0, len / 1000.0, grade });
    }
    double L = 0.0, rise = 0.0;
    for (const Seg &sg : up) { L += sg.lenKm; rise += sg.lenKm * sg.grade; }
    if (L <= 0.0) return;
    double P = rise / L; // average gradient of the uphill parts, in %
    for (const Seg &sg : up) {
        double pts_i = sg.lenKm * sg.grade * sg.grade / 10.0 + 4.0 * (sg.grade / P) * (sg.lenKm / L) * sg.grade;
        cotacolSegments.append({ sg.startKm, sg.startKm + sg.lenKm, pts_i });
        cotacolTotal += pts_i;
    }
}

double VideoWindow::cotacolEarned(double routeKm) const
{
    double earned = 0.0;
    for (const CotacolSegment &sg : cotacolSegments) {
        if (routeKm >= sg.endKm) earned += sg.points;
        else if (routeKm > sg.startKm) earned += sg.points * (routeKm - sg.startKm) / (sg.endKm - sg.startKm);
        else break;
    }
    return earned;
}

void VideoWindow::showEvent(QShowEvent *event)
{
    GcChartWindow::showEvent(event);
    if (init  && (state == PlaybackState::Playing || state == PlaybackState::Paused)) {
        foreach(MeterWidget* p_meterWidget , m_metersWidget)
            if (!(profileHidden && (dynamic_cast<ElevationMeterWidget*>(p_meterWidget) || dynamic_cast<ElevationZoomedMeterWidget*>(p_meterWidget)))) p_meterWidget->show();
        updatePausedLabel();
    }
}

void VideoWindow::hideEvent(QHideEvent *event)
{
    GcChartWindow::hideEvent(event);
    if (init) {
        foreach(MeterWidget* p_meterWidget , m_metersWidget)
            p_meterWidget->hide();
        if (pausedLabel) pausedLabel->hide();
    }
}

VideoSyncFilePoint VideoWindow::VideoSyncPointAdjust(const VideoSyncFilePoint& vsfp) const
{
    VideoSyncFilePoint r(vsfp);
    r.secs *= videoSyncTimeAdjustFactor;
    r.km *= videoSyncDistanceAdjustFactor;
    return r;
}

void VideoWindow::startPlayback()
{
    Lock lock(stateLock);

    resetClimbing();

#ifdef GC_VIDEO_VLC
    if (!m) return; // ignore if no media selected

    // stop playback & wipe player
    libvlc_media_player_t* capture_mp = this->mp;
    vlcDispatch.AsyncCall([capture_mp](){libvlc_media_player_stop(capture_mp); });

    /* set the media to playback */
    libvlc_media_t* capture_m = this->m;
    vlcDispatch.AsyncCall([capture_mp, capture_m](){libvlc_media_player_set_media(capture_mp, capture_m); });

    /* Reset playback rate */
    /* If video speed will be controlled by a sync file, set almost stationary
       until first telemetry update. Otherwise (re)set to normal rate */
    float rate = 1.0f;
    if (context->currentVideoSyncFile() && context->currentVideoSyncFile()->Points.count() > 1)
        rate = 0.1f;
    vlcDispatch.AsyncCall([capture_mp, rate](){libvlc_media_player_set_rate(capture_mp, rate); });

    /* play the media_player */
    vlcDispatch.AsyncCall([capture_mp] () { libvlc_media_player_play(capture_mp); });

    m_MediaChanged = false;
#endif

#ifdef GC_VIDEO_QT6
    // open the media object
    float rate = 1.0f;
    if (context->currentVideoSyncFile() && context->currentVideoSyncFile()->Points.count() > 1)
        rate = 0.1f;
    mp->setPlaybackRate(rate);
    mp->play();
#endif

    // Compute VideoSync unit correction factors.
    videoSyncTimeAdjustFactor = 1.;
    videoSyncDistanceAdjustFactor = 1.;
    VideoSyncFile* currentVideoSyncFile = context->currentVideoSyncFile();
    if (currentVideoSyncFile) {

        // VideoSync Distance Correction.

        // Adjust distance factor wrt ratio of videosync distance duration to ergfile workout duraction
        // For example if videosync is for a route is 20 km long, and workout says it is 15km long, then
        // videosync's distances must all be adjusted by 15 / 20.

        // This commonly occurs when a gpx file is used for workout with an older
        // tts used for videosync. Example: CH_Umbrail, or pretty much any older
        // tacx video where tts doesn't contain location data.
        // Only applies to distance-slope (CRS) workouts
        double videoSyncDistanceMeters = currentVideoSyncFile->distance() * 1000.;
        if (videoSyncDistanceMeters > 0.) {
            ErgFile* currentErgFile = context->currentErgFile();
            if (currentErgFile && currentErgFile->mode() == ErgFileFormat::crs) {
                double ergFileDistanceMeters = currentErgFile->duration();
                if (ergFileDistanceMeters > 0.) {
                    videoSyncDistanceAdjustFactor = ergFileDistanceMeters / videoSyncDistanceMeters;
                }
            }
        }

        // VideoSync Time Correction.

        // Videosync files will often declare a framerate that differs from its associated
        // video's frame rate. The videosyncs declarated time points must be translated
        // into video time. This is done by multiplying all videosync time by the
        // videoSyncFrameAdjustFactor, which is Videosync-FrameRate / Actual-Media-FrameRate.

        // The videoSyncFrameAdjustFactor is applied by loading each videosync point through the
        // VideoSyncTimeAdjust method and using its rewritten form.

        // This rewrite must wait until media load time since that is the earliest that we can
        // query for media's actual frame rate.

        // This issue occurs on almost all tacx virtual rides.
#ifdef GC_VIDEO_VLC
        double videoSyncFrameRate = currentVideoSyncFile->videoFrameRate();
        if (videoSyncFrameRate > 0.) {
            libvlc_media_player_t* capture_mp = this->mp;
            double mediaFrameRate = vlcDispatch.SyncCall<double>([capture_mp] () { return libvlc_media_player_get_fps(capture_mp); });
            if (mediaFrameRate > 0.) {
                videoSyncTimeAdjustFactor = videoSyncFrameRate / mediaFrameRate;
            }
        }
#endif
#if defined(GC_VIDEO_QT6)
        double videoSyncFrameRate = currentVideoSyncFile->videoFrameRate();
        if (videoSyncFrameRate > 0.) {
            bool ok=false;
            auto md = mp->metaData();
            auto rate = md.value(QMediaMetaData::VideoFrameRate);
            
            double mediaFrameRate = rate.toReal(&ok);
            if (mediaFrameRate > 0.) {
                videoSyncTimeAdjustFactor = videoSyncFrameRate / mediaFrameRate;
            }
            if (!ok) //fallback to duration
            {
                // QT5 doesn't expose media frame rate so make due with duration.
                double videoSyncDuration = currentVideoSyncFile->duration();
                if (videoSyncDuration > 0) {
                    double mediaDuration = (double)mp->duration();
                    if (mediaDuration > 0) {
                        videoSyncTimeAdjustFactor = mediaDuration / videoSyncDuration;
                    }
                }
            }
        }
#endif
    }

    state = PlaybackState::Playing;
    updatePausedLabel();

    showMeters();

#if defined(GC_VIDEO_QT6)
    // Like TTS4, go straight to full screen when a ride with a video starts (Esc returns)
    if (!fsWindow && isVisible() && !mp->source().isEmpty()) {
        QTimer::singleShot(800, this, [this]() {
            if (!fsWindow && state == PlaybackState::Playing && isVisible()) toggleVideoFullScreen();
        });
    }
#endif
}

void VideoWindow::stopPlayback()
{
#if defined(GC_VIDEO_QT6)
    // leave full screen when the ride ends
    if (fsWindow) QTimer::singleShot(0, this, [this]() { if (fsWindow) toggleVideoFullScreen(); });
#endif

    Lock lock(stateLock);

    // Widget communication... its very important that all widgets
    // are done and do not try to paint after 'the stop' has begun.
    // QT paints on a different thread from widget paint method, so
    // we must get acknowledgement from all widgets that someone has
    // attempted to paint after stop was seen. If we don't see that
    // we must assume qt is still painting a widget.

    // Careful notification process:

    // 1.) If we havent started playback then do nothing here.
    if (state == PlaybackState::None)
        return;

    // 2.) Let everyone know we're now officially not running,
    //     even before we actually call video stop.
    state = PlaybackState::None;
    updatePausedLabel();

    // 3.) Tell all the widgets to stop, and tell them to hide.
    //     The hide means they will no longer see paint.

    // We do this stuff before calling stop, because stop is a
    // synchronous operation that expects to be able to tear
    // down decoder and its resources.
    foreach(MeterWidget * p_meterWidget, m_metersWidget) {
        p_meterWidget->stopPlayback();
        p_meterWidget->hide();
    }

#ifdef GC_VIDEO_VLC
    if (!m) return; // ignore if no media selected

    // stop playback & wipe player
    libvlc_media_player_t* capture_mp = this->mp;
    vlcDispatch.AsyncCall([capture_mp]{ libvlc_media_player_stop(capture_mp); });
#endif

#if defined(GC_VIDEO_QT6)
    mp->stop();
#endif
}

void VideoWindow::pausePlayback()
{
    Lock lock(stateLock);
    if (!hasActiveVideo())
        return;

    state = PlaybackState::Paused;
    updatePausedLabel();

#ifdef GC_VIDEO_VLC
    if (!m) return; // ignore if no media selected

    // stop playback & wipe player
    libvlc_media_player_t* capture_mp = this->mp;
    vlcDispatch.AsyncCall([capture_mp]{libvlc_media_player_set_pause(capture_mp, true); });
#endif

#if defined(GC_VIDEO_QT6)
    mp->pause();
#endif
}

void VideoWindow::resumePlayback()
{
    Lock lock(stateLock);
    if (!hasActiveVideo())
        return;

#ifdef GC_VIDEO_VLC
    if (!m) return; // ignore if no media selected

    // stop playback & wipe player
    if(m_MediaChanged)
        startPlayback();
    else {
        libvlc_media_player_t* capture_mp = this->mp;
        vlcDispatch.AsyncCall([capture_mp]{libvlc_media_player_set_pause(capture_mp, false); });
    }
#endif

#if defined(GC_VIDEO_QT6)
    mp->play();
#endif

    state = PlaybackState::Playing;
    updatePausedLabel();
}

void VideoWindow::telemetryUpdate(const RealtimeData &rtd)
{
    if (!isVisible())
        return;

    Lock lock(stateLock);
    if (!hasActiveVideo())
        return;
    
    bool metric = GlobalContext::context()->useMetricUnits;

    // Keep a running total of the altitude gained (only meaningful for slope/route workouts)
    if (rtd.mode != ErgFileFormat::erg && rtd.mode != ErgFileFormat::mrc) {
        double altitude = rtd.getAltitude();
        if (lastClimbAltitudeValid) {
            double delta = altitude - lastClimbAltitude;
            // ignore big jumps, which come from seeking/rewinding rather than riding
            if (delta > 0.0 && delta < 10.0) climbedMeters += delta;
        }
        lastClimbAltitude = altitude;
        lastClimbAltitudeValid = true;
    }

    foreach(MeterWidget* p_meterWidget , m_metersWidget)
    {
        QString myQstr1 = p_meterWidget->Source();
        std::string smyStr1 = myQstr1.toStdString();
        if (p_meterWidget->Source() == QString("None"))
        {
            p_meterWidget->AltText = p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("Speed"))
        {
            p_meterWidget->Value = rtd.getSpeed() * (metric ? 1.0 : MILES_PER_KM);
            p_meterWidget->Text = QString::number((int)p_meterWidget->Value).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = QString(".") +QString::number((int)(p_meterWidget->Value * 10.0) - (((int) p_meterWidget->Value) * 10)) + (metric ? tr(" kph") : tr(" mph")) + p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("Elevation"))
        {
            // Do not show in ERG mode
            if (rtd.mode == ErgFileFormat::erg || rtd.mode == ErgFileFormat::mrc)
            {
                p_meterWidget->setWindowOpacity(0); // Hide the widget
            }
            p_meterWidget->Value = rtd.getRouteDistance();
            ElevationMeterWidget* elevationMeterWidget = dynamic_cast<ElevationMeterWidget*>(p_meterWidget);
            if (!elevationMeterWidget)
                qDebug() << "Error: Elevation keyword used but widget is not elevation type";
            else
            {
                elevationMeterWidget->setContext(context);
                elevationMeterWidget->gradientValue = rtd.getSlope();
            }
        }



        else if (p_meterWidget->Source() == QString("ElevationZoomed"))
        {
            // Do not show in ERG mode
            if (rtd.mode == ErgFileFormat::erg || rtd.mode == ErgFileFormat::mrc)
            {
                p_meterWidget->setWindowOpacity(0); // Hide the widget
            }
            p_meterWidget->Value = rtd.getRouteDistance();
            ElevationZoomedMeterWidget* elevationZoomedMeterWidget = dynamic_cast<ElevationZoomedMeterWidget*>(p_meterWidget);
            if (!elevationZoomedMeterWidget)
                qDebug() << "Error: ElevationZoomed keyword used but widget is not elevation type";
            else
            {
                elevationZoomedMeterWidget->setContext(context);
                elevationZoomedMeterWidget->gradientValue = rtd.getSlope();
            }
        }




        else if (p_meterWidget->Source() == QString("LiveMap"))
        {
            LiveMapWidget* liveMapWidget = dynamic_cast<LiveMapWidget*>(p_meterWidget);
            if (!liveMapWidget)
                qDebug() << "Error: LiveMap keyword used but widget is not LiveMap type";
            else
            {
                double dLat = rtd.getLatitude();
                double dLon = rtd.getLongitude();
                double dAlt = rtd.getAltitude();

                // show/plot or hide depending on existance of valid location
                // data, only when there is a video to play
                geolocation geo(dLat, dLon, dAlt);
                if (geo.IsReasonableGeoLocation())
                {
                    liveMapWidget->plotNewLatLng(dLat, dLon);
                }
            }
        }
        else if (p_meterWidget->Source() == QString("Cadence"))
        {
            p_meterWidget->Value = rtd.getCadence();
            p_meterWidget->Text = QString::number((int)p_meterWidget->Value).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("Watt"))
        {
            p_meterWidget->Value =  rtd.getWatts();
            p_meterWidget->Text = QString::number((int)p_meterWidget->Value).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("Altitude"))
        {
            p_meterWidget->Value =  rtd.getAltitude() * (metric ? 1.0 : FEET_PER_METER);
            p_meterWidget->Text = QString::number((int)p_meterWidget->Value).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = (metric ? tr(" m") : tr(" feet")) + p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("Calories"))
        {
            // Work done in kJ; for cycling 1 kJ of work is roughly 1 kcal burned
            p_meterWidget->Value = rtd.getJoules();
            p_meterWidget->Text = QString::number((int)round(p_meterWidget->Value)).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = tr(" kcal") + p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("Cotacol"))
        {
            if (cotacolErgFile != context->currentErgFile()) computeCotacol();
            p_meterWidget->Value = cotacolEarned(rtd.getRouteDistance());
            p_meterWidget->Text = QString::number((int)round(p_meterWidget->Value)).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = (QString("/%1 ").arg((int)round(cotacolTotal)) + QChar(0x2605)) + p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("Climbing"))
        {
            p_meterWidget->Value = climbedMeters * (metric ? 1.0 : FEET_PER_METER);
            p_meterWidget->Text = QString::number((int)p_meterWidget->Value).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = ((metric ? QString(" m ") : QString(" ft ")) + QChar(0x2191)) + p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("HRM"))
        {
            p_meterWidget->Value =  rtd.getHr();
            p_meterWidget->Text = QString::number((int)p_meterWidget->Value).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("Load"))
        {
            if (rtd.mode == ErgFileFormat::erg || rtd.mode == ErgFileFormat::mrc) {
                p_meterWidget->Value = rtd.getLoad();
                p_meterWidget->Text = QString("%1").arg(round(p_meterWidget->Value)).rightJustified(p_meterWidget->textWidth);
                p_meterWidget->AltText = tr("w") +  p_meterWidget->AltTextSuffix;
            } else {
                p_meterWidget->Value = rtd.getSlope();
                // gradient without a minus sign; an arrow shows climbing or descending
                double grade = fabs(p_meterWidget->Value);
                p_meterWidget->Text = QString::number((int)grade).rightJustified(p_meterWidget->textWidth);
                p_meterWidget->AltText = QString(".") + QString::number(((int)(grade * 10.0)) % 10) + tr("%") + QString(" ")
                    + QChar(p_meterWidget->Value < -0.05 ? 0x2193 : (p_meterWidget->Value > 0.05 ? 0x2191 : 0x2192)) + p_meterWidget->AltTextSuffix;
            }
        }
        else if (p_meterWidget->Source() == QString("Distance"))
        {
            p_meterWidget->Value = rtd.getDistance() * (metric ? 1.0 : MILES_PER_KM);
            p_meterWidget->Text = QString::number((int) p_meterWidget->Value).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = QString(".") + QString::number(((int)(p_meterWidget->Value * 100.0)) % 100).rightJustified(2, '0') + (metric ? tr(" km") : tr(" mi")) + p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("Time"))
        {
            p_meterWidget->Value = round(rtd.value(RealtimeData::Time)/100.0)/10.0;
            p_meterWidget->Text = time_to_string(trunc(p_meterWidget->Value)).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = p_meterWidget->AltTextSuffix; // whole seconds only
        }
        else if (p_meterWidget->Source() == QString("LapTime"))
        {
            p_meterWidget->Value = round(rtd.value(RealtimeData::LapTime)/100.0)/10.0;
            p_meterWidget->Text = time_to_string(trunc(p_meterWidget->Value)).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = QString(".") + QString::number((int)(p_meterWidget->Value * 10.0) - (((int) p_meterWidget->Value) * 10)) + p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("LapTimeRemaining"))
        {
            p_meterWidget->Value = round(rtd.value(RealtimeData::LapTimeRemaining)/100.0)/10.0;
            p_meterWidget->Text = time_to_string(trunc(p_meterWidget->Value)).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = QString(".") + QString::number((int)(p_meterWidget->Value * 10.0) - (((int) p_meterWidget->Value) * 10)) + p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("ErgTimeRemaining"))
        {
            p_meterWidget->Value = round(rtd.value(RealtimeData::ErgTimeRemaining)/100.0)/10.0;
            p_meterWidget->Text = time_to_string(trunc(p_meterWidget->Value)).rightJustified(p_meterWidget->textWidth);
            p_meterWidget->AltText = QString(".") + QString::number((int)(p_meterWidget->Value * 10.0) - (((int) p_meterWidget->Value) * 10)) + p_meterWidget->AltTextSuffix;
        }
        else if (p_meterWidget->Source() == QString("TrainerStatus"))
        {
            p_meterWidget->AltText = p_meterWidget->AltTextSuffix;

            if (!rtd.getTrainerStatusAvailable())
            {  // we don't have status from trainer thus we cannot indicate anything on screen
                p_meterWidget->Text = tr("");
            }
            else if (rtd.getTrainerCalibRequired())
            {
                p_meterWidget->setColor(QColor(255,0,0,180));
                p_meterWidget->Text = tr("Calibration required");
            }
            else if (rtd.getTrainerConfigRequired())
            {
                p_meterWidget->setColor(QColor(255,0,0,180));
                p_meterWidget->Text = tr("Configuration required");
            }
            else if (rtd.getTrainerBrakeFault())
            {
                p_meterWidget->setColor(QColor(255,0,0,180));
                p_meterWidget->Text = tr("brake fault");
            }
            else if (rtd.getTrainerReady())
            {
                p_meterWidget->setColor(QColor(0,255,0,180));
                p_meterWidget->Text = tr("Ready");
            }
            else
            {
                p_meterWidget->Text = tr("");
            }
        }
        else
        {
            for (RealtimeData::DataSeries series : RealtimeData::listDataSeries()) {
                if (p_meterWidget->Source() == RealtimeData::seriesSymbol(series)) {
                    p_meterWidget->Value = rtd.value(series);
                    p_meterWidget->Text = QString::number((int)p_meterWidget->Value).rightJustified(p_meterWidget->textWidth);
                    p_meterWidget->AltText = p_meterWidget->AltTextSuffix;
                    break;
                }
            }
        }
    }

    // The Meter Widgets need to follow the Video Window when it moves
    // (main window moves, scrolling...), we check the position at every update
    if(mapToGlobal(pos()) != prevPosition) resizeEvent(NULL);

    foreach(MeterWidget* p_meterWidget , m_metersWidget)
        p_meterWidget->update();

#ifdef GC_VIDEO_NONE
    Q_UNUSED(rtd)
#endif

#if defined (GC_VIDEO_VLC) || defined (GC_VIDEO_QT6)
    if (PlaybackState::Playing != state)
        return;

    // find the curPosition
    if (context->currentVideoSyncFile())
    {
        // when we selected a videosync file in training mode (rlv...):

        QVector<VideoSyncFilePoint> VideoSyncFiledataPoints = context->currentVideoSyncFile()->Points;
        if (VideoSyncFiledataPoints.count()<2) return;

        if (curPosition > VideoSyncFiledataPoints.count() - 1 || curPosition < 1)
            curPosition = 1; // minimum curPosition is 1 as we will use [curPosition-1]

        // Ensure distance is within bounds of the videosyncfile.
        double CurrentDistance = qBound(0.0, rtd.getRouteDistance(), context->currentVideoSyncFile()->distance());

        // make sure the current position is less than the new distance
        while ((VideoSyncPointAdjust(VideoSyncFiledataPoints[curPosition]).km > CurrentDistance) && (curPosition > 1))
            curPosition--;
        while ((VideoSyncPointAdjust(VideoSyncFiledataPoints[curPosition]).km <= CurrentDistance) && (curPosition < VideoSyncFiledataPoints.count()-1))
            curPosition++;

        /* Create an RFP to represent where we are */
        VideoSyncFilePoint syncPrevious = VideoSyncPointAdjust(VideoSyncFiledataPoints[curPosition-1]);
        VideoSyncFilePoint syncNext     = VideoSyncPointAdjust(VideoSyncFiledataPoints[curPosition]);

        double syncKmDelta = syncNext.km - syncPrevious.km;
        double syncKphDelta = syncNext.kph - syncPrevious.kph;
        double syncTimeDelta = syncNext.secs - syncPrevious.secs;
        double distanceFactor, speedFactor, timeFactor, timeExtra;

        // Calculate how far we are between points in terms of distance
        if (syncKmDelta == 0) distanceFactor = 0.0;
        else distanceFactor = (CurrentDistance - syncPrevious.km) / syncKmDelta;

        // Now create the appropriate factors and interpolate the
        // video speed and time for the point we have reached.
        // If there has been no acceleration we can just use use the distance factor
        if (syncKphDelta == 0) {
            // Constant filming speed
            rfp.kph = syncPrevious.kph;
            rfp.secs = syncPrevious.secs + syncTimeDelta * distanceFactor;
        }
        else {
            // Calculate time difference because of change in speed
            timeExtra = syncTimeDelta - ((syncKmDelta / syncPrevious.kph) * 3600);
            if (syncKphDelta > 0) {
                // The filming speed increased
                speedFactor = qPow(distanceFactor, 0.66667);
                timeFactor = qPow(distanceFactor, 0.33333);
                rfp.kph = syncPrevious.kph + speedFactor * syncKphDelta;
            }
            else {
                // The filming speed decreased
                speedFactor = 1 - qPow(distanceFactor, 1.5);
                timeFactor = qPow(distanceFactor, 3.0);
                rfp.kph = syncNext.kph - speedFactor * syncKphDelta;
            }
            rfp.secs = syncPrevious.secs + (distanceFactor * (syncTimeDelta - timeExtra)) + (timeFactor * timeExtra);
        }
        rfp.km = CurrentDistance;

        // set video rate ( theoretical : video rate = training speed / ghost speed)
        float rate;
        float video_time_shift_ms;

#ifdef GC_VIDEO_VLC
        libvlc_media_player_t* capture_mp = this->mp;
        video_time_shift_ms = (rfp.secs * 1000.0 - vlcDispatch.SyncCall<double>([capture_mp]{ return libvlc_media_player_get_time(capture_mp); }));
#else
        video_time_shift_ms = (rfp.secs * 1000.0 - mp->position() );
#endif
        if (rfp.kph == 0.0)
            rate = 1.0;
        else
            rate = rtd.getSpeed() / rfp.kph;

        //if video is far (empiric) from ghost:
        if (fabs(video_time_shift_ms) > 5000)
        {
            double rfp_secs = rfp.secs;
#ifdef GC_VIDEO_VLC
            vlcDispatch.AsyncCall([capture_mp, rfp_secs]{ libvlc_media_player_set_time(capture_mp, (libvlc_time_t)(rfp_secs * 1000.0)); });
#else
            mp->setPosition(rfp_secs * 1000.0);
#endif

        }
        else {
            // otherwise add "small" empiric corrective parameter to get video back to ghost position:
            rate *= 1.0 + (video_time_shift_ms / 10000.0);
        }

#ifdef GC_VIDEO_VLC
        vlcDispatch.AsyncCall([capture_mp, rate]{ libvlc_media_player_set_pause(capture_mp, (rate < 0.01)); });
#else
        if (rate < 0.01)
            mp->pause();
        else 
            mp->play();
#endif
        // change video rate but only if there is a significant change
        if ((rate != 0.0) && (fabs((rate - currentVideoRate) / rate) > 0.05))
        {
#ifdef GC_VIDEO_VLC
            vlcDispatch.AsyncCall([capture_mp, rate]{ libvlc_media_player_set_rate(capture_mp, rate); });
#else
            mp->setPlaybackRate(rate);
#endif
            currentVideoRate = rate;
        }
    }
#endif

}

void VideoWindow::seekPlayback(long ms)
{
    Lock lock(stateLock);
    if (!hasActiveVideo())
        return;

#ifdef GC_VIDEO_NONE
    Q_UNUSED(ms)
#endif

#ifdef GC_VIDEO_VLC
    if (!m) return;
#endif
    
    // when we selected a videosync file in training mode (rlv...)
    if (context->currentVideoSyncFile())
    {
        // Nothing to do here, videosync distance adjustments are handled elsewhere.
    }
    else
    {
#ifdef GC_VIDEO_VLC
        // seek to ms position in current file
        libvlc_media_player_t* capture_mp = this->mp;
        vlcDispatch.AsyncCall([capture_mp, ms]{ libvlc_media_player_set_time(capture_mp, (libvlc_time_t)ms); });
#else
#if defined(GC_VIDEO_QT6)
        mp->setPosition(ms);
#else
        Q_UNUSED(ms)
#endif
#endif
    }
}

void VideoWindow::mediaSelected(QString filename)
{
#ifdef GC_VIDEO_NONE
    Q_UNUSED(filename);
#endif

#ifdef GC_VIDEO_VLC

    // VLC

    // stop any current playback
    stopPlayback();

    // release whatever is already loaded
    if (m) {
        libvlc_media_t* capture_m = this->m;
        vlcDispatch.AsyncCall([capture_m]{ libvlc_media_release(capture_m); });
    }
    m = NULL;

    if (filename.endsWith("/DVD") || (filename != "" && QFile(filename).exists())) {

        // properly encode the filename as URL (with all special characters)
        filename =  QUrl::toPercentEncoding(filename, "/\\", "");
#ifdef Q_OS_LINUX
        QString fileURL = "file://" + filename.replace("\\", "/");
#else
        // A Windows "c:\xyz\abc def.avi" filename should become file:///c:/xyz/abc%20def.avi
        QString fileURL = "file:///" + filename.replace("\\", "/");
#endif

        //qDebug()<<"file url="<<fileURL;
        /* open media */
        std::string loc = filename.endsWith("/DVD") ? "dvd://" : fileURL.toLocal8Bit().constData();
        libvlc_instance_t* capture_inst = this->inst;
        m = vlcDispatch.SyncCall<libvlc_media_t*>([capture_inst, loc]{ return libvlc_media_new_location(capture_inst, loc.c_str()); });

        /* set the media to playback */
        if (m) {
            libvlc_media_player_t* capture_mp = this->mp;
            libvlc_media_t* capture_m = this->m;
            vlcDispatch.AsyncCall([capture_mp, capture_m]{ libvlc_media_player_set_media(capture_mp, capture_m); });
        }

        m_MediaChanged = true;
    }
#endif

#ifdef GC_VIDEO_QT6
    // QT MEDIA
    if (filename != "")
        mp->setSource(QUrl::fromLocalFile(filename));

#endif
    if(context->isRunning) startPlayback();
}

MediaHelper::MediaHelper()
{
    // construct a list of supported types
    // Using the basic list from the VLC
    // Wiki here: http://www.videolan.org/vlc/features.html and then looked for
    // the common extensions used from here: http://www.fileinfo.com/filetypes/video
    supported << ".3GP";
    supported << ".ASF";
    supported << ".AVI";
    supported << ".DIVX";
    supported << ".FLV";
    supported << ".M4V";
    supported << ".MKV";
    supported << ".MOV";
    supported << ".MP4";
    supported << ".MPEG";
    supported << ".MPG";
    supported << ".MXF";
    supported << ".VOB";
    supported << ".WMV";
}

MediaHelper::~MediaHelper()
{
}

QStringList
MediaHelper::listMedia(QDir dir)
{
    QStringList returning;

    // go through the sub directories
    QDirIterator directory_walker(dir, QDirIterator::Subdirectories | QDirIterator::FollowSymlinks);

    while(directory_walker.hasNext()){
        directory_walker.next();

        // whizz through every file in the directory
        // if it has the right extension then we are happy
        QString name = directory_walker.filePath();
        foreach(QString extension, supported) {
            if (name.endsWith(extension, Qt::CaseInsensitive)) {
                name.remove(dir.absolutePath());
                if(name.startsWith('/') || name.startsWith('\\')) // remove '/' (linux/mac) or '\' (windows?)
                    name.remove(0,1);
                returning << name;
                break;
            }
        }
    }
    return returning;
}

bool
MediaHelper::isMedia(QString name)
{
    foreach (QString extension, supported) {
        if (name.endsWith(extension, Qt::CaseInsensitive))
            return true;
    }
    return false;
}
