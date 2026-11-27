/***********************************************************************
ofApp.cpp - main openframeworks app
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

#include "ofApp.h"

ofApp::ofApp()
	: sandSurfaceRenderer(nullptr)
{
}

ofApp::~ofApp()
{
	sandboxTcpBridge.closeServer();
	if (sandSurfaceRenderer) {
		delete sandSurfaceRenderer;
		sandSurfaceRenderer = nullptr;
	}
}

void ofApp::setup() {
	// OF basics
	ofSetFrameRate(60);
	ofBackground(0);
	ofSetVerticalSync(true);
	ofSetLogLevel(OF_LOG_VERBOSE);
	ofSetLogLevel("ofThread", OF_LOG_WARNING);
	ofSetLogLevel("ofFbo", OF_LOG_ERROR);
	ofSetLogLevel("ofShader", OF_LOG_ERROR);
	ofSetLogLevel("ofxKinect", OF_LOG_WARNING);

	// Setup kinectProjector
	kinectProjector = std::make_shared<KinectProjector>(projWindow);
	kinectProjector->setup(true);
	
	// Setup sandSurfaceRenderer
	sandSurfaceRenderer = new SandSurfaceRenderer(kinectProjector, projWindow);
	sandSurfaceRenderer->setup(true);
	
	// Retrieve variables
	ofVec2f kinectRes = kinectProjector->getKinectRes();
	ofVec2f projRes = ofVec2f(projWindow->getWidth(), projWindow->getHeight());
	ofRectangle kinectROI = kinectProjector->getKinectROI();
	mainWindowROI = ofRectangle(
		(ofGetWindowWidth() - kinectRes.x) / 2.0f,
		(ofGetWindowHeight() - kinectRes.y) / 2.0f,
		kinectRes.x,
		kinectRes.y
	);

	mapGameController.setup(kinectProjector);
	mapGameController.setProjectorRes(projRes);
	mapGameController.setKinectRes(kinectRes);
	mapGameController.setKinectROI(kinectROI);

	boidGameController.setup(kinectProjector);
	boidGameController.setProjectorRes(projRes);
	boidGameController.setKinectRes(kinectRes);
	boidGameController.setKinectROI(kinectROI);

	sandboxTcpBridge.setup(kinectProjector, projRes, kinectRes, kinectROI);
	kinectProjector->setExternalBridgeStatus(
		sandboxTcpBridge.getStatusSummary(),
		sandboxTcpBridge.getStatusColor()
	);
}


void ofApp::update() {
	// Call kinectProjector->update() first during the update function()
	kinectProjector->update();
	sandSurfaceRenderer->update();
	
	if (kinectProjector->getKinectROI() != mapGameController.getKinectROI())
	{
		ofRectangle kinectROI = kinectProjector->getKinectROI();
		mapGameController.setKinectROI(kinectROI);
		boidGameController.setKinectROI(kinectROI);
		sandboxTcpBridge.setKinectROI(kinectROI);
	}

	sandboxTcpBridge.update();
	kinectProjector->setExternalBridgeStatus(
		sandboxTcpBridge.getStatusSummary(),
		sandboxTcpBridge.getStatusColor()
	);

	if (!sandboxTcpBridge.shouldSuppressLegacyGames())
	{
		mapGameController.update();
		boidGameController.update();
	}
}


void ofApp::draw() 
{
	float x = mainWindowROI.x;
	float y = mainWindowROI.y;
	float w = mainWindowROI.width;
	float h = mainWindowROI.height;
	bool isRunning = (kinectProjector->GetApplicationState() == KinectProjector::APPLICATION_STATE_RUNNING);

	if (isRunning)
	{
		sandSurfaceRenderer->drawMainWindow(x, y, w, h);
		if (!sandboxTcpBridge.shouldSuppressLegacyGames())
		{
			boidGameController.drawMainWindow(x, y, w, h);
			mapGameController.drawMainWindow(x, y, w, h);
		}
	}

	kinectProjector->drawMainWindow(x, y, w, h);

	// Draw external TCP bridge preview and interactive socket controls in both SETUP and RUNNING
	if (kinectProjector->GetApplicationState() != KinectProjector::APPLICATION_STATE_CALIBRATING)
	{
		sandboxTcpBridge.drawMainWindow(x, y, w, h, isRunning);
	}
}

void ofApp::drawProjWindow(ofEventArgs &args) 
{
	ofSetColor(255, 255, 255);
	KinectProjector::Application_state state = kinectProjector->GetApplicationState();

	if (state == KinectProjector::APPLICATION_STATE_RUNNING)
	{
		if (sandboxTcpBridge.isServerOpen() && sandboxTcpBridge.hasRemoteFrame())
		{
			if (sandboxTcpBridge.shouldDrawTopographyUnderneath())
			{
				sandSurfaceRenderer->drawProjectorWindow();
			}
			sandboxTcpBridge.drawProjectorWindow();
		}
		else
		{
			sandSurfaceRenderer->drawProjectorWindow();
			if (!sandboxTcpBridge.shouldSuppressLegacyGames())
			{
				mapGameController.drawProjectorWindow();
				boidGameController.drawProjectorWindow();
			}
		}
	}
	else if (state != KinectProjector::APPLICATION_STATE_CALIBRATING &&
	         sandboxTcpBridge.isServerOpen() &&
	         sandboxTcpBridge.hasRemoteFrame())
	{
		// Allow dry-run / lab bench projection testing even in SETUP state without Kinect
		sandboxTcpBridge.drawProjectorWindow();
	}
	else
	{
		kinectProjector->drawProjectorWindow();
	}
}

void ofApp::keyPressed(int key) 
{
	if (key == 'b' || key == 'B')
	{
		if (kinectProjector->GetApplicationState() != KinectProjector::APPLICATION_STATE_CALIBRATING)
		{
			sandboxTcpBridge.toggleServer();
		}
		return;
	}

	if (key == 'c')
	{
		kinectProjector->SaveKinectColorImage();
		return;
	}
	else if (key == 'd')
	{
		kinectProjector->SaveFilteredDepthImage();
		return;
	}

	if (key == ' ' && kinectProjector->GetApplicationState() == KinectProjector::APPLICATION_STATE_SETUP)
	{
		kinectProjector->startApplication();
		return;
	}

	// Suppress legacy built-in games while the External TCP Bridge socket is open
	if (sandboxTcpBridge.shouldSuppressLegacyGames())
	{
		return;
	}

	if (key == ' ')
	{
		if (kinectProjector->GetApplicationState() == KinectProjector::APPLICATION_STATE_RUNNING && 
			boidGameController.isIdle())
		{
			if (mapGameController.isIdle())
			{
				mapGameController.setDebug(kinectProjector->getDumpDebugFiles());
				mapGameController.StartGame();
			}
			else
			{
				mapGameController.ButtonPressed();
			}
		}
	}
	else if (key == 'f' || key == 'r')
	{
		if (kinectProjector->GetApplicationState() == KinectProjector::APPLICATION_STATE_RUNNING)
		{
			if (mapGameController.isIdle())
			{
				boidGameController.setDebug(kinectProjector->getDumpDebugFiles());
				boidGameController.StartGame(2);
			}
			else 
			{
				mapGameController.EndButtonPressed();
			}
		}
	}
	else if (key == '1')
	{
		if (kinectProjector->GetApplicationState() == KinectProjector::APPLICATION_STATE_RUNNING && mapGameController.isIdle())
		{
			boidGameController.setDebug(kinectProjector->getDumpDebugFiles());
			boidGameController.StartGame(0);
		}
	}
	else if (key == '2') 
	{
		if (kinectProjector->GetApplicationState() == KinectProjector::APPLICATION_STATE_RUNNING && mapGameController.isIdle())
		{
			boidGameController.setDebug(kinectProjector->getDumpDebugFiles());
			boidGameController.StartGame(1);
		}
	}
	else if (key == '3')
	{
		if (kinectProjector->GetApplicationState() == KinectProjector::APPLICATION_STATE_RUNNING && mapGameController.isIdle())
		{
			boidGameController.setDebug(kinectProjector->getDumpDebugFiles());
			boidGameController.StartGame(2);
		}
	}
	else if (key == '4')
	{
		if (kinectProjector->GetApplicationState() == KinectProjector::APPLICATION_STATE_RUNNING && mapGameController.isIdle())
		{
			boidGameController.setDebug(kinectProjector->getDumpDebugFiles());
			boidGameController.StartGame(3);
		}
	}
	else if (key == 'm')
	{
		if (kinectProjector->GetApplicationState() == KinectProjector::APPLICATION_STATE_RUNNING && mapGameController.isIdle())
		{
			boidGameController.setDebug(kinectProjector->getDumpDebugFiles());
			boidGameController.StartSeekMotherGame();
		}
	}
	else if (key == 't')
	{
		mapGameController.setDebug(kinectProjector->getDumpDebugFiles());
		mapGameController.RealTimeTestMe();
	}
	else if (key == 'w')
	{
		mapGameController.setDebug(kinectProjector->getDumpDebugFiles());
		mapGameController.DebugTestMe();
	}
}

void ofApp::keyReleased(int key) {

}

void ofApp::mouseMoved(int x, int y) {

}

void ofApp::mouseDragged(int x, int y, int button) {
	kinectProjector->mouseDragged(x - mainWindowROI.x, y - mainWindowROI.y, button);
}

void ofApp::mousePressed(int x, int y, int button) 
{
	if (mainWindowROI.inside((float)x, (float)y))
	{
		kinectProjector->mousePressed(x - mainWindowROI.x, y - mainWindowROI.y, button);
	}
}

void ofApp::mouseReleased(int x, int y, int button) {
	kinectProjector->mouseReleased(x - mainWindowROI.x, y - mainWindowROI.y, button);
}

void ofApp::mouseEntered(int x, int y) {

}

void ofApp::mouseExited(int x, int y) {

}

void ofApp::windowResized(int w, int h) {
	if (kinectProjector) {
		ofVec2f kinectRes = kinectProjector->getKinectRes();
		mainWindowROI = ofRectangle(
			(w - kinectRes.x) / 2.0f,
			(h - kinectRes.y) / 2.0f,
			kinectRes.x,
			kinectRes.y
		);
	}
	sandboxTcpBridge.onWindowResized(w, h);
}

void ofApp::gotMessage(ofMessage msg) {

}

void ofApp::dragEvent(ofDragInfo dragInfo) {

}
