/***********************************************************************
Main.cpp
Copyright (c) 2016-2017 Thomas Wolf and Rasmus R. Paulsen (people.compute.dtu.dk/rapa)

This file is part of the Magic Sand.

The Magic Sand is free software; you can redistribute it
and/or modify it under the terms of the GNU General Public License as
published by the Free Software Foundation; either version 2 of the
License, or (at your option) any later version.

The Magic Sand is distributed in the hope that it will be
useful, but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
General Public License for more details.

You should have received a copy of the GNU General Public License along
with the Augmented Reality Sandbox; if not, write to the Free Software
Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
***********************************************************************/


#include "ofMain.h"
#include "ofApp.h"

#if defined(TARGET_LINUX) && !defined(TARGET_RASPBERRY_PI)
#include <X11/Xlib.h>

class ProjectorPlacement {
public:
    ProjectorPlacement(ofAppBaseWindow& window, int x, int y)
        : window(window), x(x), y(y) {}

    void update(ofEventArgs&) {
        if (remainingAttempts == 0 || ofGetElapsedTimef() < nextAttempt) {
            return;
        }

        Display* display = window.getX11Display();
        const Window projector = window.getX11Window();
        if (!display || !projector) {
            remainingAttempts = 0;
            return;
        }

        --remainingAttempts;
        nextAttempt = ofGetElapsedTimef() + 0.25f;

        XWindowAttributes attributes{};
        if (!XGetWindowAttributes(display, projector, &attributes) ||
            attributes.map_state != IsViewable) {
            return;
        }

        const Window root = attributes.root;
        int actualX, actualY;
        Window child;
        if (XTranslateCoordinates(display, projector, root, 0, 0, &actualX, &actualY, &child) &&
            actualX == x && actualY == y) {
            remainingAttempts = 0;
            return;
        }

        // The window manager can override GLFW's position while the window is hidden.
        XEvent event{};
        event.xclient.type = ClientMessage;
        event.xclient.display = display;
        event.xclient.window = projector;
        event.xclient.message_type = XInternAtom(display, "_NET_MOVERESIZE_WINDOW", false);
        event.xclient.format = 32;
        event.xclient.data.l[0] = StaticGravity | (1L << 8) | (1L << 9) | (1L << 12);
        event.xclient.data.l[1] = x;
        event.xclient.data.l[2] = y;
        XSendEvent(display, root, false, SubstructureRedirectMask | SubstructureNotifyMask, &event);
        XFlush(display);
    }

private:
    ofAppBaseWindow& window;
    int x;
    int y;
    int remainingAttempts = 8;
    float nextAttempt = 0.0f;
};
#endif

const std::string MagicSandVersion = "1.5.4.2";

bool setWindowDimensions(ofGLFWWindowSettings& settings, int windowsNum) {
	int count;
	GLFWmonitor** monitors = glfwGetMonitors(&count);
	cout << "Number of screens found: " << count << endl;
	if (count > windowsNum) {
		int xM; int yM;
		glfwGetMonitorPos(monitors[windowsNum], &xM, &yM); // We take the first monitor
		const GLFWvidmode * desktopMode = glfwGetVideoMode(monitors[windowsNum]);

        cout << "Monitor " << windowsNum << " size: " << desktopMode->width << "x" << desktopMode->height << endl;
		
		if (windowsNum == 0)
		{
			// Make main window almost full screen - but just a bit of space around to be able to grab other windows
			settings.width = desktopMode->width * 4.0 / 5.0;
			settings.height = desktopMode->height * 4.0 / 5.0;
		}
		else
		{
			// Projector window full screen
			settings.width = desktopMode->width;
			settings.height = desktopMode->height;
		}

		settings.setPosition(ofVec2f(xM, yM));

		return true;
	}
	else {
		settings.width = 1600; // Default settings
		settings.height = 800;
		settings.setPosition(ofVec2f(0, 0));
		return false;
	}

}

//========================================================================
int main() {
	const char* envDataPath = getenv("OF_DATA_PATH");
	if (envDataPath && envDataPath[0] != '\0') {
		if (ofDirectory::doesDirectoryExist(envDataPath, false)) {
			string p = ofFilePath::addTrailingSlash(envDataPath);
			ofSetDataPathRoot(p);
			cout << "[Magic-Sand] OF_DATA_PATH successfully configured: " << p << endl;
		} else {
			cerr << "[Magic-Sand] Warning: OF_DATA_PATH is not an accessible directory: " << envDataPath << endl;
		}
	}

	ofGLFWWindowSettings settings;
//	setFirstWindowDimensions(settings);
	//settings.width = 1200;
 //	settings.height = 600;
    settings.width = 1600; // Default settings
    settings.height = 800;
    settings.setPosition(ofVec2f(0, 0));
	settings.resizable = true;
	settings.decorated = true;
	settings.title = "Magic-Sand " + MagicSandVersion;
	shared_ptr<ofAppBaseWindow> mainWindow = ofCreateWindow(settings);
    
	setWindowDimensions(settings, 0);
	mainWindow->setWindowPosition(ofGetScreenWidth() / 2 - settings.width / 2, ofGetScreenHeight() / 2 - settings.height / 2);
    mainWindow->setWindowShape(settings.width, settings.height);
    
    const bool hasProjectorMonitor = setWindowDimensions(settings, 1);
    const char* windowed = getenv("MAGIC_SAND_PROJECTOR_WINDOWED");
    const bool projectorWindowed = windowed && std::string(windowed) == "1";
    settings.title = "Magic-Sand Projector Output";
    settings.decorated = settings.resizable = !hasProjectorMonitor || projectorWindowed;
    if (hasProjectorMonitor && projectorWindowed) {
        const ofVec2f origin = settings.getPosition();
        settings.width = std::min(settings.width * 4 / 5, 960);
        settings.height = std::min(settings.height * 4 / 5, 720);
        settings.setPosition(origin + ofVec2f(32, 32));
    } else if (!hasProjectorMonitor) {
        settings.width = 960;
        settings.height = 720;
        settings.setPosition(ofVec2f(60, 60));
    }
	settings.shareContextWith = mainWindow;
	shared_ptr<ofAppBaseWindow> secondWindow = ofCreateWindow(settings);
	secondWindow->setWindowPosition(settings.getPosition().x, settings.getPosition().y);
	secondWindow->setWindowShape(settings.width, settings.height);
	secondWindow->setVerticalSync(false);

#if defined(TARGET_LINUX) && !defined(TARGET_RASPBERRY_PI)
    const ofVec2f projectorPosition = settings.getPosition();
    ProjectorPlacement placement(*secondWindow, projectorPosition.x, projectorPosition.y);
    if (hasProjectorMonitor && !projectorWindowed) {
        ofAddListener(secondWindow->events().draw, &placement, &ProjectorPlacement::update);
    }
#endif

	shared_ptr<ofApp> mainApp(new ofApp);
	ofAddListener(secondWindow->events().draw, mainApp.get(), &ofApp::drawProjWindow);
	mainApp->projWindow = secondWindow;
		
	ofRunApp(mainWindow, mainApp);
	ofRunMainLoop();
#if defined(TARGET_LINUX) && !defined(TARGET_RASPBERRY_PI)
    if (hasProjectorMonitor && !projectorWindowed) {
        ofRemoveListener(secondWindow->events().draw, &placement, &ProjectorPlacement::update);
    }
#endif
}
