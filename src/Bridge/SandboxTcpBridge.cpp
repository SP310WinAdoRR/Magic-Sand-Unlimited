/***********************************************************************
SandboxTcpBridge.cpp - Game-Agnostic Black-Box TCP Stream Bridge (HAL)
***********************************************************************/

#include "SandboxTcpBridge.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <zlib.h>

#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #pragma comment(lib, "ws2_32.lib")
    typedef int socklen_t;
#else
    #include <arpa/inet.h>
    #include <errno.h>
    #include <fcntl.h>
    #include <netinet/in.h>
    #include <netinet/tcp.h>
    #include <poll.h>
    #include <signal.h>
    #include <sys/socket.h>
    #include <unistd.h>
#endif

namespace {

const size_t HEADER_SIZE_BYTES = 16;
const uint32_t MAX_PACKET_PAYLOAD_BYTES = 8U * 1024U * 1024U; // 8 MB defensive cap
const size_t MAX_VIDEO_PIXELS_BYTES = 2560U * 1600U * 4U;

inline void writeLE16(uint8_t* dst, uint16_t val) {
    dst[0] = static_cast<uint8_t>(val & 0xFFU);
    dst[1] = static_cast<uint8_t>((val >> 8) & 0xFFU);
}

inline void writeLE32(uint8_t* dst, uint32_t val) {
    dst[0] = static_cast<uint8_t>(val & 0xFFU);
    dst[1] = static_cast<uint8_t>((val >> 8) & 0xFFU);
    dst[2] = static_cast<uint8_t>((val >> 16) & 0xFFU);
    dst[3] = static_cast<uint8_t>((val >> 24) & 0xFFU);
}

inline void writeLEFloat32(uint8_t* dst, float val) {
    uint32_t raw = 0;
    std::memcpy(&raw, &val, 4);
    writeLE32(dst, raw);
}

inline uint16_t readLE16(const uint8_t* src) {
    return static_cast<uint16_t>(src[0]) |
           (static_cast<uint16_t>(src[1]) << 8);
}

inline uint32_t readLE32(const uint8_t* src) {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8) |
           (static_cast<uint32_t>(src[2]) << 16) |
           (static_cast<uint32_t>(src[3]) << 24);
}

void closeSocketDescriptor(int& fd) {
    if (fd >= 0) {
#ifdef _WIN32
        shutdown(fd, SD_BOTH);
        closesocket(fd);
#else
        shutdown(fd, SHUT_RDWR);
        close(fd);
#endif
        fd = -1;
    }
}

bool setSocketNonBlocking(int fd) {
#ifdef _WIN32
    u_long mode = 1;
    return ioctlsocket(fd, FIONBIO, &mode) == 0;
#else
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

// Strict writeAll over non-blocking TCP socket with bounded poll wait
bool writeAllSocket(int fd, const uint8_t* buf, size_t totalLen, const std::atomic<bool>& stopFlag) {
    size_t sentTotal = 0;
    while (sentTotal < totalLen && !stopFlag.load()) {
#ifdef _WIN32
        int n = send(fd, reinterpret_cast<const char*>(buf + sentTotal), static_cast<int>(totalLen - sentTotal), 0);
#else
        ssize_t n = send(fd, buf + sentTotal, totalLen - sentTotal, MSG_NOSIGNAL);
#endif
        if (n > 0) {
            sentTotal += static_cast<size_t>(n);
            continue;
        }
        if (n == 0) {
            return false;
        }
#ifndef _WIN32
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            int pr = poll(&pfd, 1, 25);
            if (pr < 0 && errno != EINTR) return false;
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return false;
            continue;
        }
#endif
        return false;
    }
    return sentTotal == totalLen;
}

// Strict readExact once header bytes have started arriving
bool readExactSocket(int fd, uint8_t* buf, size_t totalLen, const std::atomic<bool>& stopFlag, int maxIdleMs = 1500) {
    size_t readTotal = 0;
    int waitedMs = 0;
    while (readTotal < totalLen && !stopFlag.load()) {
#ifdef _WIN32
        int n = recv(fd, reinterpret_cast<char*>(buf + readTotal), static_cast<int>(totalLen - readTotal), 0);
#else
        ssize_t n = recv(fd, buf + readTotal, totalLen - readTotal, 0);
#endif
        if (n > 0) {
            readTotal += static_cast<size_t>(n);
            waitedMs = 0;
            continue;
        }
        if (n == 0) {
            return false; // Peer orderly shutdown
        }
#ifndef _WIN32
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (waitedMs >= maxIdleMs) {
                return false;
            }
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            int pr = poll(&pfd, 1, 20);
            if (pr < 0 && errno != EINTR) return false;
            if (pfd.revents & (POLLERR | POLLNVAL)) return false;
            if (pr == 0) {
                waitedMs += 20;
            }
            continue;
        }
#endif
        return false;
    }
    return readTotal == totalLen;
}

void buildPacketHeader(uint8_t* dst, uint8_t msgType, uint16_t flags, uint32_t payloadLen, uint32_t seq) {
    writeLE32(dst + 0, CSandboxTcpBridge::PROTOCOL_MAGIC);
    dst[4] = CSandboxTcpBridge::PROTOCOL_VERSION;
    dst[5] = msgType;
    writeLE16(dst + 6, flags);
    writeLE32(dst + 8, payloadLen);
    writeLE32(dst + 12, seq);
}

} // namespace

CSandboxTcpBridge::CSandboxTcpBridge()
    : projRes(800.0f, 600.0f),
      kinectRes(640.0f, 480.0f),
      kinectROI(0.0f, 0.0f, 640.0f, 480.0f),
      gui(nullptr),
      tglSocketOpen(nullptr),
      inputPort(nullptr),
      lblStatus(nullptr),
      tglBlendTopography(nullptr),
      tglHandFilter(nullptr),
      tglSyntheticWave(nullptr),
      btnOpenSocket(nullptr),
      btnCloseSocket(nullptr),
      btnDisconnectClear(nullptr),
      serverOpen(false),
      stopRequested(false),
      dropClientRequested(false),
      clientConnected(false),
      connState(STATE_CLOSED),
      listenPort(7000),
      activeListenFd(-1),
      streamCols(160),
      streamRows(120),
      targetTxFps(30),
      blendOverTopography(false),
      handOcclusionFilter(true),
      syntheticTestMap(false),
      maxHandCeilingMm(110.0f),
      lastSampleTimeSec(0.0f),
      txSequence(0),
      pendingOutboundSeq(0),
      lastSentOutboundSeq(0),
      stagedVideoW(0),
      stagedVideoH(0),
      stagedVideoChannels(0),
      stagedRenderMode(0),
      hasNewVideoFrame(false),
      clearDisplayRequested(false),
      textureReady(false),
      activeRenderMode(0),
      txFramesWindow(0),
      rxFramesWindow(0),
      measuredTxFps(0.0f),
      measuredRxFps(0.0f),
      lastStatsTickSec(0.0f),
      lastGuiSyncSec(0.0f),
      lastSyncedState(STATE_CLOSED)
{
#ifndef _WIN32
    signal(SIGPIPE, SIG_IGN);
#endif
}

CSandboxTcpBridge::~CSandboxTcpBridge() {
    closeServer();
    if (gui) {
        delete gui;
        gui = nullptr;
    }
}

void CSandboxTcpBridge::setup(
    std::shared_ptr<KinectProjector> const& k,
    const ofVec2f& projResolution,
    const ofVec2f& kinectResolution,
    const ofRectangle& roi
) {
    kinectProjector = k;
    projRes = projResolution;
    kinectRes = kinectResolution;
    kinectROI = roi;

    const char* envPort = std::getenv("MAGIC_SAND_TCP_PORT");
    if (envPort && envPort[0] != '\0') {
        int parsed = std::atoi(envPort);
        if (parsed >= 1024 && parsed <= 65535) {
            listenPort = parsed;
        }
    }

    const char* envSynth = std::getenv("MAGIC_SAND_SYNTHETIC_MAP");
    if (envSynth && (std::strcmp(envSynth, "1") == 0 || std::strcmp(envSynth, "true") == 0)) {
        syntheticTestMap = true;
    }

    setupGui();

    const char* envAutoOpen = std::getenv("MAGIC_SAND_AUTO_TCP");
    if (envAutoOpen && (std::strcmp(envAutoOpen, "1") == 0 || std::strcmp(envAutoOpen, "true") == 0)) {
        openServer(listenPort);
    }

    syncGuiWidgets(true);
}

void CSandboxTcpBridge::setupGui() {
    if (gui) {
        delete gui;
        gui = nullptr;
    }

    gui = new ofxDatGui(ofxDatGuiAnchor::NO_ANCHOR);
    gui->setWidth(290);

    lblStatus = gui->addLabel("Socket: CLOSED");
    lblStatus->setStripeColor(ofColor(130, 130, 130));

    tglSocketOpen = gui->addToggle("TCP Server Active [B]", serverOpen.load());
    tglSocketOpen->setStripeColor(ofColor::cyan);

    btnOpenSocket = gui->addButton("Open Socket Connection");
    btnOpenSocket->setStripeColor(ofColor(40, 210, 110));

    btnCloseSocket = gui->addButton("Close Socket Connection");
    btnCloseSocket->setStripeColor(ofColor(235, 75, 75));

    inputPort = gui->addTextInput("TCP Port", ofToString(listenPort));
    inputPort->setStripeColor(ofColor::skyBlue);

    auto optionsFolder = gui->addFolder("Stream & Lab Filters", ofColor::orange);
    tglBlendTopography = optionsFolder->addToggle("Blend Over Topography", blendOverTopography);
    tglHandFilter = optionsFolder->addToggle("Hand Filter (<110mm)", handOcclusionFilter);
    tglSyntheticWave = optionsFolder->addToggle("Synthetic Test Map", syntheticTestMap);
    btnDisconnectClear = optionsFolder->addButton("Reset Client / Clear Image");

    gui->addHeader(":: External Engine (TCP HAL) ::", false);

    gui->onToggleEvent(this, &CSandboxTcpBridge::onToggleEvent);
    gui->onButtonEvent(this, &CSandboxTcpBridge::onButtonEvent);
    gui->onTextInputEvent(this, &CSandboxTcpBridge::onTextInputEvent);

    onWindowResized(ofGetWindowWidth(), ofGetWindowHeight());
    gui->setAutoDraw(false);
}

void CSandboxTcpBridge::onWindowResized(int windowW, int /*windowH*/) {
    if (gui) {
        int gx = std::max(280, (windowW - static_cast<int>(gui->getWidth())) / 2);
        gui->setPosition(gx, 0);
    }
}

void CSandboxTcpBridge::onToggleEvent(ofxDatGuiToggleEvent e) {
    if (e.target == tglSocketOpen) {
        if (e.checked) {
            if (!openServer(listenPort)) {
                tglSocketOpen->setChecked(false);
            }
        } else {
            closeServer();
        }
    } else if (e.target == tglBlendTopography) {
        blendOverTopography = e.checked;
    } else if (e.target == tglHandFilter) {
        handOcclusionFilter = e.checked;
    } else if (e.target == tglSyntheticWave) {
        syntheticTestMap = e.checked;
    }
}

void CSandboxTcpBridge::onButtonEvent(ofxDatGuiButtonEvent e) {
    if (e.target == btnOpenSocket) {
        if (!serverOpen.load()) {
            openServer(listenPort);
        }
    } else if (e.target == btnCloseSocket) {
        if (serverOpen.load()) {
            closeServer();
        }
    } else if (e.target == btnDisconnectClear) {
        disconnectClient();
        clearRemoteFrame();
    }
}

void CSandboxTcpBridge::onTextInputEvent(ofxDatGuiTextInputEvent e) {
    if (e.target == inputPort) {
        int parsed = ofToInt(e.text);
        if (parsed >= 1024 && parsed <= 65535) {
            listenPort = parsed;
            if (serverOpen.load()) {
                closeServer();
                openServer(listenPort);
            }
        } else {
            inputPort->setText(ofToString(listenPort));
        }
    }
}

bool CSandboxTcpBridge::openServer(int port) {
    if (port >= 1024 && port <= 65535) {
        listenPort = port;
    }
    closeServer();

#ifdef _WIN32
    WSADATA wsaData;
    WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

    int lfd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (lfd < 0) {
        connState.store(STATE_PORT_ERROR);
        {
            std::lock_guard<std::mutex> lk(stateMutex);
            lastErrorText = "socket() failed";
        }
        syncGuiWidgets(true);
        return false;
    }

    int reuse = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    setSocketNonBlocking(lfd);

    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(listenPort));

    if (bind(lfd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0 || listen(lfd, 2) < 0) {
#ifndef _WIN32
        int err = errno;
#else
        int err = WSAGetLastError();
#endif
        closeSocketDescriptor(lfd);
        connState.store(STATE_PORT_ERROR);
        {
            std::lock_guard<std::mutex> lk(stateMutex);
            lastErrorText = "Port " + ofToString(listenPort) + " busy (errno " + ofToString(err) + ")";
        }
        ofLogError("SandboxTcpBridge") << "Failed to bind/listen TCP port " << listenPort << " (errno=" << err << ")";
        syncGuiWidgets(true);
        return false;
    }

    activeListenFd = lfd;
    stopRequested.store(false);
    dropClientRequested.store(false);
    serverOpen.store(true);
    clientConnected.store(false);
    connState.store(STATE_LISTENING);
    {
        std::lock_guard<std::mutex> lk(stateMutex);
        connectedPeerLabel.clear();
        lastErrorText.clear();
    }

    workerThread = std::thread(&CSandboxTcpBridge::networkThreadLoop, this, lfd, listenPort);
    ofLogNotice("SandboxTcpBridge") << "TCP HAL Server OPEN on 0.0.0.0:" << listenPort;
    syncGuiWidgets(true);
    return true;
}

void CSandboxTcpBridge::closeServer() {
    stopRequested.store(true);
    serverOpen.store(false);
    clientConnected.store(false);

    if (activeListenFd >= 0) {
        closeSocketDescriptor(activeListenFd);
    }
    if (workerThread.joinable()) {
        workerThread.join();
    }

    connState.store(STATE_CLOSED);
    measuredTxFps = 0.0f;
    measuredRxFps = 0.0f;
    clearRemoteFrame();
    {
        std::lock_guard<std::mutex> lk(stateMutex);
        connectedPeerLabel.clear();
    }
    ofLogNotice("SandboxTcpBridge") << "TCP HAL Server CLOSED.";
    syncGuiWidgets(true);
}

void CSandboxTcpBridge::toggleServer() {
    if (serverOpen.load()) {
        closeServer();
    } else {
        openServer(listenPort);
    }
}

void CSandboxTcpBridge::disconnectClient() {
    dropClientRequested.store(true);
}

void CSandboxTcpBridge::clearRemoteFrame() {
    clearDisplayRequested.store(true);
    textureReady = false;
    std::lock_guard<std::mutex> lk(inboundMutex);
    stagedVideoPixels.clear();
    hasNewVideoFrame = false;
}

bool CSandboxTcpBridge::shouldDrawTopographyUnderneath() const {
    if (!serverOpen.load() || !textureReady) {
        return true;
    }
    if (activeRenderMode == 1) return true;
    if (activeRenderMode == 2) return false;
    return blendOverTopography;
}

std::string CSandboxTcpBridge::getStatusSummary() const {
    ConnectionState st = getConnectionState();
    if (st == STATE_CLOSED) {
        return "TCP Bridge: Closed (Port " + ofToString(listenPort) + ")";
    }
    if (st == STATE_PORT_ERROR) {
        std::lock_guard<std::mutex> lk(stateMutex);
        return "TCP Bridge: ERROR (" + lastErrorText + ")";
    }
    if (st == STATE_LISTENING) {
        return "TCP Bridge: Listening :" + ofToString(listenPort);
    }
    std::string peer;
    {
        std::lock_guard<std::mutex> lk(stateMutex);
        peer = connectedPeerLabel;
    }
    return "TCP Bridge: Connected " + peer +
           " (TX " + ofToString(measuredTxFps, 0) + " / RX " + ofToString(measuredRxFps, 0) + " FPS)";
}

ofColor CSandboxTcpBridge::getStatusColor() const {
    ConnectionState st = getConnectionState();
    switch (st) {
        case STATE_CONNECTED:  return ofColor(40, 230, 110);
        case STATE_LISTENING:  return ofColor(255, 190, 40);
        case STATE_PORT_ERROR: return ofColor(255, 65, 65);
        default:               return ofColor(160, 160, 160);
    }
}

void CSandboxTcpBridge::setProjectorRes(const ofVec2f& pr) { projRes = pr; }
void CSandboxTcpBridge::setKinectRes(const ofVec2f& kr) { kinectRes = kr; }
void CSandboxTcpBridge::setKinectROI(const ofRectangle& roi) {
    if (kinectROI != roi) {
        lastValidSandMm.clear();
        kinectROI = roi;
    }
}

bool CSandboxTcpBridge::isUvOrientationFlipped() const {
    if (!kinectProjector) return false;
    bool projFlipped = kinectProjector->isCalibrated() ? kinectProjector->getProjectionFlipped() : false;
    bool inv = kinectProjector->getIsInverted();
    return projFlipped != inv;
}

void CSandboxTcpBridge::update() {
    float now = ofGetElapsedTimef();

    if (gui) {
        gui->update();
    }

    if (clearDisplayRequested.exchange(false)) {
        textureReady = false;
    }

    // Keep texture uploads on the OpenGL thread.
    {
        std::vector<uint8_t> localBuf;
        int w = 0, h = 0, ch = 0;
        uint8_t rmode = 0;
        bool gotFrame = false;
        {
            std::lock_guard<std::mutex> lk(inboundMutex);
            if (hasNewVideoFrame && !stagedVideoPixels.empty()) {
                localBuf.swap(stagedVideoPixels);
                w = stagedVideoW;
                h = stagedVideoH;
                ch = stagedVideoChannels;
                rmode = stagedRenderMode;
                hasNewVideoFrame = false;
                gotFrame = true;
            }
        }
        if (gotFrame && w > 0 && h > 0 && (ch == 3 || ch == 4)) {
            size_t expectedBytes = static_cast<size_t>(w) * static_cast<size_t>(h) * static_cast<size_t>(ch);
            if (localBuf.size() == expectedBytes) {
                ofImageType imgType = (ch == 4) ? OF_IMAGE_COLOR_ALPHA : OF_IMAGE_COLOR;
                activeVideoPixels.setFromPixels(localBuf.data(), w, h, imgType);
                remoteTexture.loadData(activeVideoPixels);
                textureReady = remoteTexture.isAllocated();
                activeRenderMode = rmode;
            }
        }
    }

    // Sample the latest terrain while a client is connected.
    if (serverOpen.load() && clientConnected.load()) {
        int fps = std::max(1, std::min(60, targetTxFps.load()));
        float interval = 1.0f / static_cast<float>(fps);
        if (now - lastSampleTimeSec >= interval) {
            sampleAndQueueElevationFrame(now);
            lastSampleTimeSec = now;
        }
    }

    // Report observed frame rates over one-second windows.
    if (now - lastStatsTickSec >= 1.0f) {
        float dt = std::max(0.001f, now - lastStatsTickSec);
        measuredTxFps = static_cast<float>(txFramesWindow.exchange(0)) / dt;
        measuredRxFps = static_cast<float>(rxFramesWindow.exchange(0)) / dt;
        lastStatsTickSec = now;
    }

    // Refresh the label at most four times per second unless the state changes.
    ConnectionState curState = getConnectionState();
    if (curState != lastSyncedState || (now - lastGuiSyncSec >= 0.25f)) {
        syncGuiWidgets(false);
        lastSyncedState = curState;
        lastGuiSyncSec = now;
    }
}

void CSandboxTcpBridge::syncGuiWidgets(bool forceUpdate) {
    if (!gui) return;

    bool openNow = serverOpen.load();
    if (tglSocketOpen && (forceUpdate || tglSocketOpen->getChecked() != openNow)) {
        tglSocketOpen->setChecked(openNow);
    }

    ConnectionState st = getConnectionState();
    ofColor col = getStatusColor();
    std::string labelTxt = "Socket: CLOSED (:" + ofToString(listenPort) + ")";
    if (st == STATE_LISTENING) {
        labelTxt = "LISTENING :" + ofToString(listenPort);
    } else if (st == STATE_CONNECTED) {
        labelTxt = "CONNECTED | TX " + ofToString(measuredTxFps, 0) + " RX " + ofToString(measuredRxFps, 0) + " FPS";
    } else if (st == STATE_PORT_ERROR) {
        labelTxt = "PORT ERROR :" + ofToString(listenPort);
    }

    if (lblStatus) {
        lblStatus->setLabel(labelTxt);
        lblStatus->setStripeColor(col);
        lblStatus->setLabelColor(col);
    }
}

void CSandboxTcpBridge::sampleAndQueueElevationFrame(float elapsedSec) {
    int cols = std::max(16, std::min(640, streamCols.load()));
    int rows = std::max(12, std::min(480, streamRows.load()));
    size_t totalCells = static_cast<size_t>(cols) * static_cast<size_t>(rows);

    const bool calibrated = kinectProjector && kinectProjector->isCalibrated();
    const bool inverted = kinectProjector && kinectProjector->getIsInverted();
    const bool flipUV = syntheticTestMap ? inverted : isUvOrientationFlipped();
    const bool hasValidRoi = kinectProjector && kinectProjector->hasRecentDepthFrame() &&
                             kinectROI.width > 8.0f && kinectROI.height > 8.0f;
    const ofVec4f plane = kinectProjector ? kinectProjector->getBasePlaneEq() : ofVec4f();
    if (lastValidSandMm.size() != totalCells || lastSampleColumns != cols || lastSamplePlane != plane) {
        lastValidSandMm.assign(totalCells, 0.0f);
    } else if (lastSampleFlipped != flipUV) {
        std::reverse(lastValidSandMm.begin(), lastValidSandMm.end());
    }
    lastSampleColumns = cols;
    lastSampleFlipped = flipUV;
    lastSamplePlane = plane;
    bool hasMeasuredSample = false;

    uint8_t metaFlags = 0;
    if (calibrated)         metaFlags |= 0x01;
    if (inverted)           metaFlags |= 0x02;
    if (syntheticTestMap)   metaFlags |= 0x04;
    if (handOcclusionFilter) metaFlags |= 0x08;

    const size_t subHeaderBytes = 16;
    const size_t matrixBytes = totalCells * sizeof(int16_t);
    const uint32_t payloadBytes = static_cast<uint32_t>(subHeaderBytes + matrixBytes);

    std::vector<uint8_t> packet(HEADER_SIZE_BYTES + payloadBytes);
    uint32_t seq = ++txSequence;
    buildPacketHeader(packet.data(), MSG_ELEVATION_FRAME, 0, payloadBytes, seq);

    uint8_t* sub = packet.data() + HEADER_SIZE_BYTES;
    writeLE16(sub + 0, static_cast<uint16_t>(cols));
    writeLE16(sub + 2, static_cast<uint16_t>(rows));
    writeLEFloat32(sub + 4, kinectROI.width);
    writeLEFloat32(sub + 8, kinectROI.height);
    sub[12] = metaFlags;
    sub[13] = 0;
    sub[14] = 0;
    sub[15] = 0;

    uint8_t* gridDst = sub + subHeaderBytes;

    // Use four nearby samples for a coarse cell and one center sample for a dense cell.
    float cellW = hasValidRoi ? (kinectROI.width / static_cast<float>(cols)) : 1.0f;
    float cellH = hasValidRoi ? (kinectROI.height / static_cast<float>(rows)) : 1.0f;
    int subSamples = (cellW >= 6.0f && cellH >= 6.0f) ? 2 : 1;

    for (int r = 0; r < rows; ++r) {
        float vNorm = (static_cast<float>(r) + 0.5f) / static_cast<float>(rows);
        float vKinect = flipUV ? (1.0f - vNorm) : vNorm;

        for (int c = 0; c < cols; ++c) {
            size_t idx = static_cast<size_t>(r * cols + c);
            float uNorm = (static_cast<float>(c) + 0.5f) / static_cast<float>(cols);
            float uKinect = flipUV ? (1.0f - uNorm) : uNorm;

            float elevMm = 0.0f;

            if (syntheticTestMap) {
                // Smooth moving mound + trench test field in [-38 mm, +44 mm]
                float dx1 = uKinect - (0.35f + 0.15f * std::cos(elapsedSec * 0.9f));
                float dy1 = vKinect - (0.45f + 0.15f * std::sin(elapsedSec * 0.9f));
                float dx2 = uKinect - (0.68f + 0.12f * std::sin(elapsedSec * 0.7f));
                float dy2 = vKinect - (0.55f + 0.12f * std::cos(elapsedSec * 0.7f));
                float mound = 44.0f * std::exp(-(dx1 * dx1 + dy1 * dy1) / 0.035f);
                float trench = -38.0f * std::exp(-(dx2 * dx2 + dy2 * dy2) / 0.030f);
                elevMm = mound + trench;
            } else if (hasValidRoi) {
                if (subSamples == 1) {
                    float kx = kinectROI.x + uKinect * kinectROI.width;
                    float ky = kinectROI.y + vKinect * kinectROI.height;
                    float sample = kinectProjector->elevationAtKinectCoord(kx, ky);
                    if (std::isfinite(sample) && sample > -300.0f && sample < 300.0f) {
                        if (handOcclusionFilter && sample > maxHandCeilingMm) {
                            elevMm = lastValidSandMm[idx];
                        } else {
                            elevMm = sample;
                            lastValidSandMm[idx] = sample;
                            hasMeasuredSample = true;
                        }
                    } else {
                        elevMm = lastValidSandMm[idx];
                    }
                } else {
                    float sum = 0.0f;
                    int count = 0;
                    for (int sy = 0; sy < subSamples; ++sy) {
                        for (int sx = 0; sx < subSamples; ++sx) {
                            float offU = ((sx + 0.5f) / subSamples - 0.5f) / static_cast<float>(cols);
                            float offV = ((sy + 0.5f) / subSamples - 0.5f) / static_cast<float>(rows);
                            float kx = kinectROI.x + ofClamp(uKinect + offU, 0.001f, 0.999f) * kinectROI.width;
                            float ky = kinectROI.y + ofClamp(vKinect + offV, 0.001f, 0.999f) * kinectROI.height;
                            float sample = kinectProjector->elevationAtKinectCoord(kx, ky);
                            if (std::isfinite(sample) && sample > -300.0f && sample < 300.0f) {
                                if (!handOcclusionFilter || sample <= maxHandCeilingMm) {
                                    sum += sample;
                                    ++count;
                                }
                            }
                        }
                    }
                    if (count > 0) {
                        elevMm = sum / static_cast<float>(count);
                        lastValidSandMm[idx] = elevMm;
                        hasMeasuredSample = true;
                    } else {
                        elevMm = lastValidSandMm[idx];
                    }
                }
            }

            float tenths = std::floor(elevMm * 10.0f + 0.5f);
            if (tenths > 32000.0f) tenths = 32000.0f;
            if (tenths < -32000.0f) tenths = -32000.0f;
            int16_t quantized = static_cast<int16_t>(tenths);
            writeLE16(gridDst + idx * 2, static_cast<uint16_t>(quantized));
        }
    }

    {
        std::lock_guard<std::mutex> lk(outboundMutex);
        if (hasMeasuredSample || syntheticTestMap) sub[12] |= 0x10;
        pendingOutboundPacket.swap(packet);
        pendingOutboundSeq = seq;
    }
}

void CSandboxTcpBridge::networkThreadLoop(int listenSocketFd, int /*boundPort*/) {
    int clientFd = -1;
    std::vector<uint8_t> payloadBuf;
    std::vector<uint8_t> txCopy;

    while (!stopRequested.load()) {
        if (dropClientRequested.exchange(false) && clientFd >= 0) {
            closeSocketDescriptor(clientFd);
            clientConnected.store(false);
            connState.store(STATE_LISTENING);
            {
                std::lock_guard<std::mutex> lk(stateMutex);
                connectedPeerLabel.clear();
            }
        }

        // Poll listening socket (and active client socket if connected)
#ifndef _WIN32
        struct pollfd pfds[2];
        int nfds = 0;
        pfds[nfds].fd = listenSocketFd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        ++nfds;

        if (clientFd >= 0) {
            pfds[nfds].fd = clientFd;
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            ++nfds;
        }

        int waitMs = (clientFd >= 0) ? 4 : 30;
        int ready = poll(pfds, nfds, waitMs);
        if (stopRequested.load()) break;
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }

        // A newly accepted connection replaces the current client.
        if (pfds[0].revents & POLLIN) {
            struct sockaddr_in peerAddr;
            socklen_t peerLen = sizeof(peerAddr);
            int accepted = accept(listenSocketFd, reinterpret_cast<struct sockaddr*>(&peerAddr), &peerLen);
            if (accepted >= 0) {
                if (clientFd >= 0) {
                    closeSocketDescriptor(clientFd);
                }
                int nodelay = 1;
                setsockopt(accepted, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
                int sndBuf = 512 * 1024;
                int rcvBuf = 1024 * 1024;
                setsockopt(accepted, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&sndBuf), sizeof(sndBuf));
                setsockopt(accepted, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvBuf), sizeof(rcvBuf));
                setSocketNonBlocking(accepted);

                clientFd = accepted;
                lastSentOutboundSeq = 0;

                char ipStr[INET_ADDRSTRLEN] = {0};
                inet_ntop(AF_INET, &peerAddr.sin_addr, ipStr, sizeof(ipStr));
                {
                    std::lock_guard<std::mutex> lk(stateMutex);
                    connectedPeerLabel = std::string(ipStr) + ":" + ofToString(ntohs(peerAddr.sin_port));
                }
                clientConnected.store(true);
                connState.store(STATE_CONNECTED);
                ofLogNotice("SandboxTcpBridge") << "External client connected: " << ipStr << ":" << ntohs(peerAddr.sin_port);
            }
        }

        // Process queued client messages before sending terrain.
        if (clientFd >= 0 && nfds > 1 && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            bool alive = true;
            while (alive && !stopRequested.load()) {
                uint8_t hdr[HEADER_SIZE_BYTES];
                ssize_t peekN = recv(clientFd, hdr, HEADER_SIZE_BYTES, MSG_PEEK);
                if (peekN == 0) {
                    alive = false;
                    break;
                }
                if (peekN < 0) {
                    if (errno == EINTR) continue;
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    alive = false;
                    break;
                }

                if (!readExactSocket(clientFd, hdr, HEADER_SIZE_BYTES, stopRequested)) {
                    alive = false;
                    break;
                }

                uint32_t magic = readLE32(hdr + 0);
                uint8_t version = hdr[4];
                uint8_t msgType = hdr[5];
                uint16_t flags = readLE16(hdr + 6);
                uint32_t payloadLen = readLE32(hdr + 8);

                if (magic != PROTOCOL_MAGIC || version != PROTOCOL_VERSION || payloadLen > MAX_PACKET_PAYLOAD_BYTES) {
                    ofLogWarning("SandboxTcpBridge") << "Invalid packet header from client (magic/version/size). Closing client.";
                    alive = false;
                    break;
                }

                payloadBuf.resize(payloadLen);
                if (payloadLen > 0) {
                    if (!readExactSocket(clientFd, payloadBuf.data(), payloadLen, stopRequested)) {
                        alive = false;
                        break;
                    }
                }

                if (!handleIncomingMessage(clientFd, msgType, flags, payloadBuf)) {
                    alive = false;
                    break;
                }
            }

            if (!alive) {
                ofLogNotice("SandboxTcpBridge") << "External client disconnected.";
                closeSocketDescriptor(clientFd);
                clientConnected.store(false);
                if (!stopRequested.load()) {
                    connState.store(STATE_LISTENING);
                }
                {
                    std::lock_guard<std::mutex> lk(stateMutex);
                    connectedPeerLabel.clear();
                }
            }
        }
#endif

        // Send the newest terrain frame, dropping older queued frames.
        if (clientFd >= 0 && !stopRequested.load()) {
            bool hasPending = false;
            {
                std::lock_guard<std::mutex> lk(outboundMutex);
                if (pendingOutboundSeq > lastSentOutboundSeq && !pendingOutboundPacket.empty()) {
                    txCopy = pendingOutboundPacket;
                    lastSentOutboundSeq = pendingOutboundSeq;
                    hasPending = true;
                }
            }
            if (hasPending) {
                if (writeAllSocket(clientFd, txCopy.data(), txCopy.size(), stopRequested)) {
                    txFramesWindow.fetch_add(1);
                } else {
                    closeSocketDescriptor(clientFd);
                    clientConnected.store(false);
                    if (!stopRequested.load()) {
                        connState.store(STATE_LISTENING);
                    }
                }
            }
        }
    }

    if (clientFd >= 0) {
        closeSocketDescriptor(clientFd);
    }
}

bool CSandboxTcpBridge::handleIncomingMessage(
    int clientFd,
    uint8_t msgType,
    uint16_t flags,
    const std::vector<uint8_t>& payload
) {
    if (msgType == MSG_VIDEO_FRAME) {
        if (payload.size() < 8) return false;
        uint16_t width = readLE16(payload.data() + 0);
        uint16_t height = readLE16(payload.data() + 2);
        uint8_t channels = payload[4];
        uint8_t renderMode = payload[5];

        if (width < 16 || width > 2560 || height < 16 || height > 1600 || (channels != 3 && channels != 4)) {
            return false;
        }

        size_t expectedRawBytes = static_cast<size_t>(width) * static_cast<size_t>(height) * static_cast<size_t>(channels);
        if (expectedRawBytes > MAX_VIDEO_PIXELS_BYTES) {
            return false;
        }

        const uint8_t* rawDataPtr = payload.data() + 8;
        size_t rawDataLen = payload.size() - 8;

        std::vector<uint8_t> decoded;
        if (flags & FLAG_ZLIB_COMPRESSED) {
            decoded.resize(expectedRawBytes);
            uLongf destLen = static_cast<uLongf>(expectedRawBytes);
            int zres = uncompress(decoded.data(), &destLen, rawDataPtr, static_cast<uLong>(rawDataLen));
            if (zres != Z_OK || static_cast<size_t>(destLen) != expectedRawBytes) {
                ofLogWarning("SandboxTcpBridge") << "zlib uncompress failed on VIDEO_FRAME (code=" << zres << ")";
                return true; // Drop corrupt frame without killing connection
            }
        } else {
            if (rawDataLen != expectedRawBytes) {
                return false;
            }
            decoded.assign(rawDataPtr, rawDataPtr + rawDataLen);
        }

        {
            std::lock_guard<std::mutex> lk(inboundMutex);
            stagedVideoPixels.swap(decoded);
            stagedVideoW = static_cast<int>(width);
            stagedVideoH = static_cast<int>(height);
            stagedVideoChannels = static_cast<int>(channels);
            stagedRenderMode = renderMode;
            hasNewVideoFrame = true;
        }
        rxFramesWindow.fetch_add(1);
        return true;
    }

    if (msgType == MSG_STREAM_CONFIG) {
        if (payload.size() >= 6) {
            int reqCols = static_cast<int>(readLE16(payload.data() + 0));
            int reqRows = static_cast<int>(readLE16(payload.data() + 2));
            int reqFps  = static_cast<int>(readLE16(payload.data() + 4));
            if (reqCols >= 16 && reqCols <= 640) streamCols.store(reqCols);
            if (reqRows >= 12 && reqRows <= 480) streamRows.store(reqRows);
            if (reqFps >= 1 && reqFps <= 60)     targetTxFps.store(reqFps);
            ofLogNotice("SandboxTcpBridge") << "Stream reconfigured by client: "
                                            << streamCols.load() << "x" << streamRows.load()
                                            << " @ " << targetTxFps.load() << " Hz";
        }
        return true;
    }

    if (msgType == MSG_CLEAR_DISPLAY) {
        clearDisplayRequested.store(true);
        return true;
    }

    if (msgType == MSG_PING) {
        uint8_t pong[HEADER_SIZE_BYTES + 4];
        uint32_t echoPayload = static_cast<uint32_t>(std::min<size_t>(4, payload.size()));
        buildPacketHeader(pong, MSG_PONG, 0, echoPayload, ++txSequence);
        if (echoPayload > 0) {
            std::memcpy(pong + HEADER_SIZE_BYTES, payload.data(), echoPayload);
        }
        return writeAllSocket(clientFd, pong, HEADER_SIZE_BYTES + echoPayload, stopRequested);
    }

    return true;
}

void CSandboxTcpBridge::drawWarpedTextureOnProjector() {
    if (!textureReady || !remoteTexture.isAllocated()) return;

    bool calibrated = (kinectProjector && kinectProjector->isCalibrated() &&
                       kinectROI.width > 10.0f && kinectROI.height > 10.0f);
    bool flipUV = isUvOrientationFlipped();

    if (!calibrated) {
        // Fallback when running uncalibrated / desktop simulator: fill projector window
        ofPushStyle();
        ofEnableAlphaBlending();
        ofSetColor(255, 255, 255, 255);
        ofPushMatrix();
        if (kinectProjector && kinectProjector->getIsInverted()) {
            ofTranslate(projRes.x, projRes.y);
            ofRotate(180.0f);
        }
        remoteTexture.draw(0.0f, 0.0f, projRes.x, projRes.y);
        ofPopMatrix();
        ofDisableAlphaBlending();
        ofPopStyle();
        return;
    }

    // Project a 16-by-12 texture mesh over the calibrated region at the base plane.
    const int gridX = 16;
    const int gridY = 12;
    float baseZ = kinectProjector->getBasePlaneOffset().z;

    ofMesh quadMesh;
    quadMesh.setMode(OF_PRIMITIVE_TRIANGLES);

    for (int iy = 0; iy <= gridY; ++iy) {
        float vNorm = static_cast<float>(iy) / static_cast<float>(gridY);
        float vKinect = flipUV ? (1.0f - vNorm) : vNorm;
        float ky = kinectROI.getMinY() + vKinect * kinectROI.height;

        for (int ix = 0; ix <= gridX; ++ix) {
            float uNorm = static_cast<float>(ix) / static_cast<float>(gridX);
            float uKinect = flipUV ? (1.0f - uNorm) : uNorm;
            float kx = kinectROI.getMinX() + uKinect * kinectROI.width;

            ofVec2f projPt = kinectProjector->kinectCoordToProjCoord(kx, ky, baseZ);
            quadMesh.addVertex(ofVec3f(projPt.x, projPt.y, 0.0f));
            quadMesh.addTexCoord(remoteTexture.getCoordFromPercent(uNorm, vNorm));
        }
    }

    int stride = gridX + 1;
    for (int iy = 0; iy < gridY; ++iy) {
        for (int ix = 0; ix < gridX; ++ix) {
            int i00 = iy * stride + ix;
            int i10 = i00 + 1;
            int i01 = (iy + 1) * stride + ix;
            int i11 = i01 + 1;

            quadMesh.addIndex(i00);
            quadMesh.addIndex(i10);
            quadMesh.addIndex(i01);

            quadMesh.addIndex(i10);
            quadMesh.addIndex(i11);
            quadMesh.addIndex(i01);
        }
    }

    ofPushStyle();
    if (!shouldDrawTopographyUnderneath()) {
        // Clean black overscan mask outside the calibrated sandbox mesh
        ofBackground(0);
    }
    ofEnableAlphaBlending();
    ofSetColor(255, 255, 255, 255);
    remoteTexture.bind();
    quadMesh.draw();
    remoteTexture.unbind();
    ofDisableAlphaBlending();
    ofPopStyle();
}

void CSandboxTcpBridge::drawProjectorWindow() {
    if (!serverOpen.load() || !textureReady) {
        return;
    }
    drawWarpedTextureOnProjector();
}

void CSandboxTcpBridge::drawMainWindow(float x, float y, float w, float h, bool isRunningState) {
    // Draw live preview of incoming external projection inside the operator's ROI viewport
    if (serverOpen.load() && textureReady && remoteTexture.isAllocated()) {
        ofPushStyle();
        ofEnableAlphaBlending();
        int previewAlpha = (isRunningState && shouldDrawTopographyUnderneath()) ? 190 : 245;
        ofSetColor(255, 255, 255, previewAlpha);
        remoteTexture.draw(x, y, w, h);
        ofDisableAlphaBlending();
        ofPopStyle();
    }

    if (serverOpen.load()) {
        ofPushStyle();
        ofColor badgeBg = isClientConnected() ? ofColor(0, 130, 65, 225) : ofColor(50, 50, 50, 220);
        std::string banner = getStatusSummary() +
                             " | Grid " + ofToString(streamCols.load()) + "x" + ofToString(streamRows.load()) +
                             (syntheticTestMap ? " [SYNTHETIC]" : "") +
                             " | [B] Open/Close";
        ofDrawBitmapStringHighlight(banner, x + 10.0f, y + h - 12.0f, badgeBg, ofColor(255, 255, 255));
        ofPopStyle();
    }

    if (gui) {
        gui->draw();
    }
}
