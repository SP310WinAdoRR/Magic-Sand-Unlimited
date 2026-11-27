/***********************************************************************
SandboxTcpBridge.h - Game-Agnostic Black-Box TCP Stream Bridge (HAL)
Streams calibrated sand elevation matrices (0.1 mm int16) OUT to any
external client and projects RGBA/RGB video frames (raw or zlib) IN
onto the calibrated Kinect-Projector sandbox surface.
***********************************************************************/

#pragma once

#include "ofMain.h"
#include "ofxDatGui.h"
#include "../KinectProjector/KinectProjector.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class CSandboxTcpBridge {
public:
    enum ConnectionState {
        STATE_CLOSED = 0,
        STATE_LISTENING = 1,
        STATE_CONNECTED = 2,
        STATE_PORT_ERROR = 3
    };

    // Wire protocol constants ("MSND" v1, Little-Endian)
    static const uint32_t PROTOCOL_MAGIC = 0x444E534DU; // 'M','S','N','D'
    static const uint8_t  PROTOCOL_VERSION = 1;

    static const uint8_t  MSG_ELEVATION_FRAME = 0x01;
    static const uint8_t  MSG_VIDEO_FRAME     = 0x10;
    static const uint8_t  MSG_STREAM_CONFIG   = 0x11;
    static const uint8_t  MSG_CLEAR_DISPLAY   = 0x12;
    static const uint8_t  MSG_PING            = 0x7F;
    static const uint8_t  MSG_PONG            = 0x80;

    static const uint16_t FLAG_ZLIB_COMPRESSED = 0x0001;

    CSandboxTcpBridge();
    ~CSandboxTcpBridge();

    void setup(
        std::shared_ptr<KinectProjector> const& k,
        const ofVec2f& projResolution,
        const ofVec2f& kinectResolution,
        const ofRectangle& roi
    );
    void update();

    // Operator UI & live preview (drawn in both SETUP and RUNNING states)
    void drawMainWindow(float x, float y, float w, float h, bool isRunningState);

    // Physical projector output (mapped onto calibrated 4-corner sandbox ROI)
    void drawProjectorWindow();

    // Socket lifecycle controls
    bool openServer(int port = -1);
    void closeServer();
    void toggleServer();
    void disconnectClient();
    void clearRemoteFrame();

    bool isServerOpen() const { return serverOpen.load(); }
    bool isClientConnected() const { return clientConnected.load(); }
    bool hasRemoteFrame() const { return textureReady; }
    bool shouldSuppressLegacyGames() const { return serverOpen.load(); }
    bool shouldDrawTopographyUnderneath() const;

    ConnectionState getConnectionState() const {
        return static_cast<ConnectionState>(connState.load());
    }
    std::string getStatusSummary() const;
    ofColor getStatusColor() const;

    void setProjectorRes(const ofVec2f& pr);
    void setKinectRes(const ofVec2f& kr);
    void setKinectROI(const ofRectangle& roi);
    void onWindowResized(int windowW, int windowH);

private:
    // GUI callbacks
    void setupGui();
    void syncGuiWidgets(bool forceUpdate = false);
    void onButtonEvent(ofxDatGuiButtonEvent e);
    void onToggleEvent(ofxDatGuiToggleEvent e);
    void onTextInputEvent(ofxDatGuiTextInputEvent e);

    // Elevation sampling on main thread (safe access to KinectProjector buffers)
    void sampleAndQueueElevationFrame(float elapsedSec);

    // Calibrated projector mesh builder
    void drawWarpedTextureOnProjector();
    bool isUvOrientationFlipped() const;

    // Background TCP worker thread
    void networkThreadLoop(int listenSocketFd, int boundPort);
    bool handleIncomingMessage(int clientFd, uint8_t msgType, uint16_t flags, const std::vector<uint8_t>& payload);

    std::shared_ptr<KinectProjector> kinectProjector;
    ofVec2f projRes;
    ofVec2f kinectRes;
    ofRectangle kinectROI;

    // Operator GUI widgets
    ofxDatGui* gui;
    ofxDatGuiToggle* tglSocketOpen;
    ofxDatGuiTextInput* inputPort;
    ofxDatGuiLabel* lblStatus;
    ofxDatGuiToggle* tglBlendTopography;
    ofxDatGuiToggle* tglHandFilter;
    ofxDatGuiToggle* tglSyntheticWave;
    ofxDatGuiButton* btnOpenSocket;
    ofxDatGuiButton* btnCloseSocket;
    ofxDatGuiButton* btnDisconnectClear;

    // Socket & worker thread state
    std::atomic<bool> serverOpen;
    std::atomic<bool> stopRequested;
    std::atomic<bool> dropClientRequested;
    std::atomic<bool> clientConnected;
    std::atomic<int> connState;
    int listenPort;
    int activeListenFd;
    std::thread workerThread;

    mutable std::mutex stateMutex;
    std::string connectedPeerLabel;
    std::string lastErrorText;

    // Configurable elevation matrix stream parameters
    std::atomic<int> streamCols;
    std::atomic<int> streamRows;
    std::atomic<int> targetTxFps;
    bool blendOverTopography;
    bool handOcclusionFilter;
    bool syntheticTestMap;
    float maxHandCeilingMm;

    std::vector<float> lastValidSandMm;
    float lastSampleTimeSec;
    uint32_t txSequence;

    // Outbound frame slot (Main thread -> Network thread)
    std::mutex outboundMutex;
    std::vector<uint8_t> pendingOutboundPacket;
    uint32_t pendingOutboundSeq;
    uint32_t lastSentOutboundSeq;

    // Inbound decoded video frame slot (Network thread -> Main OpenGL thread)
    std::mutex inboundMutex;
    std::vector<uint8_t> stagedVideoPixels;
    int stagedVideoW;
    int stagedVideoH;
    int stagedVideoChannels;
    uint8_t stagedRenderMode;
    bool hasNewVideoFrame;
    std::atomic<bool> clearDisplayRequested;

    // OpenGL texture owned exclusively by main thread
    ofPixels activeVideoPixels;
    ofTexture remoteTexture;
    bool textureReady;
    uint8_t activeRenderMode;

    // Telemetry counters
    std::atomic<uint32_t> txFramesWindow;
    std::atomic<uint32_t> rxFramesWindow;
    float measuredTxFps;
    float measuredRxFps;
    float lastStatsTickSec;
    float lastGuiSyncSec;
    ConnectionState lastSyncedState;
};
