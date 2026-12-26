#include "ViewPort.h"

#include <algorithm>
#include <string>
#include <cstdio>
#include <chrono>
#include <cmath>

using namespace std;

ViewPort::ViewPort() {
}

ViewPort::~ViewPort() {
}

void ViewPort::resize(int width, int height) {

	m_windowWidth = clampPositive(width);
	m_windowHeight = clampPositive(height);

	glViewport(0, 0, m_windowWidth, m_windowHeight);
}

// =============================================================================
// 3D PROJECTION
// =============================================================================
void ViewPort::applyPerspective(float fovDegrees) {
	m_fov = fovDegrees;

	glViewport(0, 0, m_windowWidth, m_windowHeight);
	
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();

	gluPerspective(
		m_fov,
		getAspect(),
		0.01,
		100.0
	);

	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity();
}

// =============================================================================
// BASIC VIEWPORT
// =============================================================================
float ViewPort::getAspect() const {
	if (m_windowHeight <= 0)
		return 1.0f;

	return
		static_cast<float>(m_windowWidth) /
		static_cast<float>(m_windowHeight);
}

// =============================================================================
// 2D OVERLAY CONTEXT
// =============================================================================
void ViewPort::beginOverlay2D() {

	glViewport(0, 0, m_windowWidth, m_windowHeight);

	glMatrixMode(GL_PROJECTION);
	glPushMatrix();
	glLoadIdentity();

	gluOrtho2D(
		0.0,
		static_cast<double>(m_windowWidth),
		static_cast<double>(m_windowHeight),
		0.0
	);

	glMatrixMode(GL_MODELVIEW);
	glPushMatrix();
	glLoadIdentity();
}

void ViewPort::endOverlay2D() {

	glMatrixMode(GL_MODELVIEW);
	glPopMatrix();

	glMatrixMode(GL_PROJECTION);
	glPopMatrix();

	glMatrixMode(GL_MODELVIEW);
}

// =============================================================================
// TEXT
// =============================================================================
void ViewPort::drawText2D(
	float x,
	float y,
	const char* text,
	void* font) {

	if (!text) return;
	glRasterPos2f(x, y);

	for (const char* p = text; *p; p++) {

		glutBitmapCharacter(font, *p);
	}
}

// =============================================================================
// PANEL ANIMATION
// =============================================================================
void ViewPort::updatePanelAnimation(bool visible) {

	const float target =
		visible
		? 1.0f
		: 0.0f;

	m_panelSlide +=
		(target - m_panelSlide) * 0.15f;

	if (m_panelSlide < 0.001f)
		m_panelSlide = 0.0f;

	if (m_panelSlide > 0.999f)
		m_panelSlide = 1.0f;
}

float ViewPort::panelOffsetX() const {

	const float hiddenX =
		-(m_panelWidth + m_margin + 24.0f);

	return hiddenX * (1.0f - m_panelSlide);	
}

// =============================================================================
// WORKSPACE FRAME
// =============================================================================
void ViewPort::drawWorkspaceFrame(
	float alpha,
	WorkspaceStatusTone tone,
	bool blink,
	const char* label) {

	const float margin = 24.0f;
	const float x0 = margin;
	const float y0 = margin;

	const float x1 =
		static_cast<float>(m_windowWidth) -
		margin;

	const float y1 =
		static_cast<float>(m_windowHeight) -
		margin;

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_TEXTURE_2D);

	glUseProgram(0);
	glEnable(GL_BLEND);

	glBlendFunc(
		GL_SRC_ALPHA,
		GL_ONE_MINUS_SRC_ALPHA
	);

	// =========================================================
	// FRAME PRESENTATION
	// =========================================================
	float frameAlpha = alpha;

	float r = 0.85f;
	float g = 0.95f;
	float b = 1.00f;

	switch (tone) {

	// -----------------------------------------------------
	// AUTO transition
	// -----------------------------------------------------
	case WorkspaceStatusTone::Transition:

		r = 1.00f;
		g = 0.65f;
		b = 0.15f;

		// Stronger than the normal passive frame.
		frameAlpha = 0.95f;

		break;


	// -----------------------------------------------------
	// Setup complete / camera handoff
	// -----------------------------------------------------
	case WorkspaceStatusTone::Ready:

		r = 0.45f;
		g = 0.95f;
		b = 1.00f;

		frameAlpha = 0.85f;

		break;


	// -----------------------------------------------------
	// Normal VitruGen workspace frame.
	// -----------------------------------------------------
	case WorkspaceStatusTone::Neutral:
	default:

		// Preserve current appearance exactly.
		r = 0.85f;
		g = 0.95f;
		b = 1.00f;

		frameAlpha = alpha;

		break;
	}


	// =========================================================
	// BLINK
	//
	// Same 0.50 second rhythm as the AUTO status line.
	// =========================================================
	if (blink) {

		using Clock = chrono::steady_clock;

		const float seconds =
			chrono::duration<float>(Clock::now().time_since_epoch()).count();

		const bool bright =
			std::fmod(seconds, 0.50f) < 0.25f;

		frameAlpha *= bright
			? 1.0f
			: 0.20f;
	}

	glLineWidth(1.0f);
	glColor4f(r, g, b, frameAlpha);
	glBegin(GL_LINE_LOOP);

	glVertex2f(x0, y0);
	glVertex2f(x1, y0);

	glVertex2f(x1, y1);
	glVertex2f(x0, y1);

	glEnd();


	if (label) {

		drawText2D(
			x0 + 18.0f,
			y0 + 30.0f,
			label,
			GLUT_BITMAP_HELVETICA_18
		);
	}
}

// =============================================================================
// PANEL BACKGROUND
// =============================================================================
void ViewPort::drawPanelBackground() {

	const float x0 = panelX(m_margin);
	const float y0 = m_margin;

	const float x1 = panelX(m_panelWidth);
	const float y1 =
		static_cast<float>(m_windowHeight) -
		m_margin;

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_TEXTURE_2D);

	glUseProgram(0);
	glEnable(GL_BLEND);

	glBlendFunc(
		GL_SRC_ALPHA,
		GL_ONE_MINUS_SRC_ALPHA
	);

	// Background.
	glColor4f(
		0.02f,
		0.04f,
		0.06f,
		0.76f * m_panelSlide
	);

	glBegin(GL_QUADS);

	glVertex2f(x0, y0);
	glVertex2f(x1, y0);
	glVertex2f(x1, y1);
	glVertex2f(x0, y1);

	glEnd();

	// Border.
	glLineWidth(1.5f);
	glColor4f(
		1.0f,
		1.0f,
		1.0f,
		0.95f *
		m_panelSlide
	);

	glBegin(GL_LINE_LOOP);

	glVertex2f(x0, y0);
	glVertex2f(x1, y0);
	glVertex2f(x1, y1);
	glVertex2f(x0, y1);

	glEnd();


	glLineWidth(1.0f);
}

// =============================================================================
// GENERIC HEADER
// =============================================================================
void ViewPort::drawPresentationHeader(const WorkspacePresentation& presentation) {

	const float x = panelX(95.0f);

	glColor4f(1.0f, 1.0f, 1.0f, m_panelSlide);
	
	drawText2D(
		x, 100.0f,
		"ANAHEIM SYSTEMS DYNAMICS",
		GLUT_BITMAP_HELVETICA_18
	);

	drawText2D(
		x, 128.0f,
		"VitruGen SIMCAD Ver 0.0.4",
		GLUT_BITMAP_HELVETICA_18
	);

	float y = 180.0f;

	if (!presentation.workspaceName.empty()) {

		drawText2D(
			x, y,
			presentation.workspaceName.c_str(),
			GLUT_BITMAP_HELVETICA_18
		);
	}

	if (!presentation.layerLabel.empty()) {

		y += 35.0f;
		glColor4f(0.72f, 0.78f, 0.82f, m_panelSlide);

		drawText2D(
			x, y,
			presentation.layerLabel.c_str(),
			GLUT_BITMAP_HELVETICA_18
		);
	}

	if (!presentation.subLayerLabel.empty()) {

		y += 28.0f;

		drawText2D(
			x, y,
			presentation
			.subLayerLabel
			.c_str(),
			GLUT_BITMAP_HELVETICA_18
		);
	}

	// Header divider
	drawSectionDivider(y + 20.0f);
}

// =============================================================================
// GENERIC ROW
// =============================================================================
void ViewPort::drawPanelRow(
	float x,
	float y,
	const WorkspacePanelRow& row) {

	float drawX = panelX(x);

	if (row.subordinate) {

		drawX += 24.0f;
	}

	if (row.selected) {

		glColor4f(0.45f, 1.0f, 0.65f, m_panelSlide);

		drawText2D(
			drawX - 28.0f,
			y,
			">",
			GLUT_BITMAP_HELVETICA_18
		);
	}
	else if (row.emphasized) {

		glColor4f(0.85f, 0.95f, 1.0f, m_panelSlide);
	}
	else {

		glColor4f(0.72f, 0.78f, 0.82f, m_panelSlide);
	}

	string line = row.label;
	
	if (!row.value.empty()) {

		line += " { ";
		line += row.value;
		line += " }";
	}

	drawText2D(
		drawX,
		y,
		line.c_str(),
		GLUT_BITMAP_HELVETICA_18
	);
}

// =============================================================================
// DIVIDER
// =============================================================================
void ViewPort::drawSectionDivider(float y) {

	const float x0 =
		panelX(m_margin + 42.0f);

	const float x1 =
		panelX(m_panelWidth - 42.0f);

	glColor4f(
		0.85f,
		0.95f,
		1.0f,
		0.45f *
		m_panelSlide
	);

	glBegin(GL_LINES);

	glVertex2f(x0, y);
	glVertex2f(x1, y);

	glEnd();
}

// =============================================================================
// GENERIC SECTIONS
// =============================================================================
void ViewPort::drawPresentationSections(const WorkspacePresentation& presentation) {

	float y = 280.0f;
	const float headingX = 95.0f;
	const float rowX = 95.0f;
	bool contentDrawn = false;

	for (const WorkspacePanelSection& section : presentation.sections) {

		if (!section.heading.empty()) {

			if (contentDrawn)
				y += 18.0f;

			drawSectionDivider(y);

			y += m_sectionSpacing;
			glColor4f(0.85f, 0.95f, 1.0f, m_panelSlide);

			drawText2D(
				panelX(headingX),
				y,
				section.heading.c_str(),
				GLUT_BITMAP_HELVETICA_18
			);

			y += m_rowSpacing;
			contentDrawn = true;
		}

		for (const WorkspacePanelRow& row : section.rows) {

			drawPanelRow(rowX, y, row);
			y += m_rowSpacing;
			contentDrawn = true;
		}
	}

	if (!presentation.statusLine.empty()) {

		if (contentDrawn) y += 10.0f;
		float statusAlpha = m_panelSlide;

		// ---------------------------------------------------------
		// Optional status-line blink.
		//
		// 0.50 second cycle:
		//     0.25 bright
		//     0.25 dim
		// ---------------------------------------------------------
		if (presentation.statusBlink) {

			using Clock =
				chrono::steady_clock;

			const float seconds =
				chrono::duration<float>(Clock::now().time_since_epoch()).count();

			const bool bright = fmod(seconds, 0.50f) < 0.25f;

			statusAlpha *= bright
				? 1.0f
				: 0.20f;
		}

		switch (presentation.statusTone) {
		case WorkspaceStatusTone::Ready:
			glColor4f(0.45f, 1.00f, 0.65f, m_panelSlide);
			break;

		case WorkspaceStatusTone::Caution:
			glColor4f(1.00f, 0.65f, 0.15f, m_panelSlide);
			break;

		case WorkspaceStatusTone::Warning:
			glColor4f(1.00f, 0.45f, 0.45f, m_panelSlide);
			break;

		case WorkspaceStatusTone::Transition:
			glColor4f(1.0f, 0.65f, 0.15f, statusAlpha);
			break;

		case WorkspaceStatusTone::Neutral:
		default:
			glColor4f(0.72f, 0.78f, 0.82f, m_panelSlide);
			break;
		}

		const string& status = presentation.statusLine;

		size_t lineStart = 0;
		float statusY = y;

		while (lineStart <= status.size()) {

			const size_t lineEnd =
				status.find('\n', lineStart);

			const string line =
				status.substr(
					lineStart,
					lineEnd == string::npos
					? string::npos
					: lineEnd - lineStart
				);

			drawText2D(
				panelX(rowX),
				statusY,
				line.c_str(),
				GLUT_BITMAP_HELVETICA_18
			);

			if (lineEnd == std::string::npos)
				break;

			lineStart = lineEnd + 1;

			statusY += m_rowSpacing;
		}
	}
}

void ViewPort::drawRuntimeStatusPanel(const WorkspaceRuntimeStatus& status) {
	if (!status.visible) return;

	// ---------------------------------------------------------
	// GOLD Ver004 runtime-status geometry.
	// ---------------------------------------------------------
	const float panelLeft = 24.0f;
	const float panelTop = 24.0f;
	const float panelBottom = 184.0f;

	const float viewportRight =
		(std::max)(panelLeft + 640.0f,
			static_cast<float>(m_windowWidth) - 24.0f);

	const float normalPanelRight =
		(std::min)(1120.0f, viewportRight);

	const float panelRight =
		status.auxiliaryVisible
		? viewportRight
		: normalPanelRight;

	// ---------------------------------------------------------
	// Optional right-side detail column.
	// ---------------------------------------------------------
	const float availableWidth = panelRight - 760.0f;

	const float auxiliaryWidth =
		(std::min)(520.0f, 
			(std::max)(360.0f, availableWidth));

	const float auxiliaryDividerX = panelRight - auxiliaryWidth;
	const float auxiliaryTextX = auxiliaryDividerX + 24.0f;

	// ---------------------------------------------------------
	// Presentation state.
	// ---------------------------------------------------------
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_TEXTURE_2D);

	glUseProgram(0);

	glEnable(GL_BLEND);

	glBlendFunc(
		GL_SRC_ALPHA,
		GL_ONE_MINUS_SRC_ALPHA
	);

	// ---------------------------------------------------------
	// Main background.
	// ---------------------------------------------------------
	glColor4f(0.02f, 0.04f, 0.06f, 0.55f);

	glBegin(GL_QUADS);

	glVertex2f(panelLeft, panelTop);
	glVertex2f(panelRight, panelTop);
	glVertex2f(panelRight, panelBottom);
	glVertex2f(panelLeft, panelBottom);

	glEnd();

	// ---------------------------------------------------------
	// Auxiliary background.
	// ---------------------------------------------------------
	if (status.auxiliaryVisible) {

		glColor4f(0.01f, 0.02f, 0.04f, 0.30f);
		glBegin(GL_QUADS);

		glVertex2f(
			auxiliaryDividerX,
			panelTop
		);

		glVertex2f(
			panelRight,
			panelTop
		);

		glVertex2f(
			panelRight,
			panelBottom
		);

		glVertex2f(
			auxiliaryDividerX,
			panelBottom
		);

		glEnd();

		glLineWidth(1.0f);
		glColor4f(0.55f, 0.72f, 0.82f, 0.52f);

		glBegin(GL_LINES);

		glVertex2f(
			auxiliaryDividerX,
			panelTop + 16.0f
		);

		glVertex2f(
			auxiliaryDividerX,
			panelBottom - 16.0f
		);

		glEnd();
	}

	// ---------------------------------------------------------
	// Main runtime column.
	// ---------------------------------------------------------
	glColor3f(0.85f, 0.95f, 1.0f);

	drawText2D(
		40.0f,
		52.0f,
		status.titleLine.c_str(),
		GLUT_BITMAP_HELVETICA_18
	);

	drawText2D(
		40.0f,
		82.0f,
		status.contextLine.c_str(),
		GLUT_BITMAP_HELVETICA_18
	);

	drawText2D(
		40.0f,
		108.0f,
		status.objectLine.c_str(),
		GLUT_BITMAP_HELVETICA_18
	);

	drawText2D(
		40.0f,
		134.0f,
		status.helpLine.c_str(),
		GLUT_BITMAP_HELVETICA_18
	);

	// ---------------------------------------------------------
	// Optional auxiliary column.
	// ---------------------------------------------------------
	if (status.auxiliaryVisible) {

		switch (status.auxiliaryStatusTone) {

		case WorkspaceStatusTone::Ready:
			glColor3f(0.28f, 1.00f, 0.42f);
			break;

		case WorkspaceStatusTone::Caution:
			glColor3f(1.00f, 0.55f, 0.08f);
			break;

		default:
			glColor3f(0.56f, 0.64f, 0.68f);
			break;
		}

		drawText2D(
			auxiliaryTextX,
			64.0f,
			status
			.auxiliaryStatusLine
			.c_str(),
			GLUT_BITMAP_HELVETICA_18
		);

		glColor3f(0.85f, 0.95f, 1.0f);

		drawText2D(
			auxiliaryTextX,
			90.0f,
			status
			.auxiliaryReferenceLine
			.c_str(),
			GLUT_BITMAP_HELVETICA_18
		);

		drawText2D(
			auxiliaryTextX,
			116.0f,
			status
			.auxiliaryTargetLine
			.c_str(),
			GLUT_BITMAP_HELVETICA_18
		);
	}
}

// =============================================================================
// FOOTER
// =============================================================================
void ViewPort::drawPresentationFooter(const WorkspacePresentation& presentation) {

	const float x = panelX(95.0f);

	const float y =
		static_cast<float>(m_windowHeight) - 135.0f;

	// Footer divider
	drawSectionDivider(y - 26.0f);

	glColor4f(0.75f, 0.75f, 0.75f, m_panelSlide);
	
	if (!presentation.footerLine1.empty()) {

		drawText2D(
			x, y,
			presentation
			.footerLine1
			.c_str(),
			GLUT_BITMAP_HELVETICA_12
		);
	}

	if (!presentation.footerLine2.empty()) {

		drawText2D(
			x, y + 34.0f,
			presentation
			.footerLine2
			.c_str(),
			GLUT_BITMAP_HELVETICA_12
		);
	}
}

// =============================================================================
// MAIN GENERIC OVERLAY
// =============================================================================
void ViewPort::drawOverlay(
	const WorkspacePresentation& presentation,
	const ObjExportPanelData* modalData) {

	const bool subLayerPanel = presentation.panelLayout == 
		WorkspacePanelLayout::SubLayer;

	updatePanelAnimation(presentation.panelVisible && !subLayerPanel);
	updateSubLayerPanelAnimation(presentation.panelVisible && subLayerPanel);

	beginOverlay2D();
	drawWorkspaceFrame(
		0.30f,
		presentation.frameTone,
		presentation.frameBlink,
		nullptr
	);

	// ---------------------------------------------------------
	// Layer-3 runtime HUD.
	//
	// GOLD draws this BEFORE the Sub-Layer control panel.
	// Therefore, when TAB opens the Sub-Layer panel, the panel
	// physically overlays the lower-left portion of the HUD.
	// ---------------------------------------------------------
	drawRuntimeStatusPanel(presentation.runtimeStatus);

	if (subLayerPanel) {

		if (m_subLayerPanelSlide > 0.0f)
			drawSubLayerPresentation(presentation);
	}
	else {

		if (m_panelSlide > 0.0f) {

			drawPanelBackground();
			drawPresentationHeader(presentation);
			drawPresentationSections(presentation);
			drawPresentationFooter(presentation);
		}
	}

	drawSelectionCursor(presentation.selectionCursor);

	// ---------------------------------------------------------
	// Host modal must render LAST.
	//
	// The active workspace, runtime HUD, and Sub-Layer panel
	// remain alive underneath it exactly like GOLD.
	// ---------------------------------------------------------
	if (modalData && modalData->mode != ObjExportPanelMode::HIDDEN)
		drawObjExportPanel(*modalData);
	else if (presentation.referenceAction != WorkspaceReferenceAction::Hidden)
		drawReferenceAction(presentation.referenceAction);

	endOverlay2D();
}

void ViewPort::drawSelectionCursor(
	const WorkspaceSelectionCursorPresentation& cursor) {
	if (!cursor.visible) return;

	glUseProgram(0);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_TEXTURE_2D);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glLineWidth(2.0f);
	glColor4f(1.0f, 1.0f, 0.15f, 0.95f);

	const float x = static_cast<float>(cursor.x);
	const float y = static_cast<float>(cursor.y);
	const float halfSize = 10.0f;
	glBegin(GL_LINES);
	glVertex2f(x - halfSize, y);
	glVertex2f(x + halfSize, y);
	glVertex2f(x, y - halfSize);
	glVertex2f(x, y + halfSize);
	glEnd();

	glLineWidth(1.0f);
}

void ViewPort::updateSubLayerPanelAnimation(bool visible) {

	const float target = visible
		? 1.0f
		: 0.0f;

	m_subLayerPanelSlide +=
		(target - m_subLayerPanelSlide) * 0.18f;

	if (m_subLayerPanelSlide < 0.001f)
		m_subLayerPanelSlide = 0.0f;

	if (m_subLayerPanelSlide > 0.999f)
		m_subLayerPanelSlide = 1.0f;
}

namespace {
string fitModalText(const string& text, float width, void* font);
}

void ViewPort::drawSubLayerPresentation(const WorkspacePresentation& presentation) {
	// =========================================================
	// PRESENTATION SHAPE VALIDATION
	// =========================================================
	const float alpha = m_subLayerPanelSlide;

	// ---------------------------------------------------------
	// GOLD Ver004 Sub-Layer geometry.
	// ---------------------------------------------------------
	const float panelWidth = m_panelWidth;
	const float x0 = m_margin;
	const float y0Visible = 170.0f;

	const float panelHeight =
		static_cast<float>(m_windowHeight) -
		y0Visible - m_margin;

	const float hiddenOffsetY = panelHeight +
		m_margin + 24.0f;

	const float y0 = y0Visible +
		hiddenOffsetY * (1.0f - alpha);

	const float x1 = x0 + panelWidth;
	const float y1 = y0 + panelHeight;

	const float sectionX = x0 + 54.0f;
	const float labelX = x0 + 84.0f;

	const float dividerX0 = x0 + 42.0f;
	const float dividerX1 = x1 - 42.0f;

	// ---------------------------------------------------------
	// Background.
	// ---------------------------------------------------------
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_TEXTURE_2D);

	glUseProgram(0);

	glEnable(GL_BLEND);

	glBlendFunc(
		GL_SRC_ALPHA,
		GL_ONE_MINUS_SRC_ALPHA
	);

	glColor4f(0.02f, 0.04f, 0.06f, 0.80f * alpha);
	glBegin(GL_QUADS);

	glVertex2f(x0, y0);
	glVertex2f(x1, y0);
	glVertex2f(x1, y1);
	glVertex2f(x0, y1);

	glEnd();

	// ---------------------------------------------------------
	// Border.
	// ---------------------------------------------------------
	glLineWidth(1.5f);
	glColor4f(1.0f, 1.0f, 1.0f,0.95f * alpha);

	glBegin(GL_LINE_LOOP);

	glVertex2f(x0, y0);
	glVertex2f(x1, y0);
	glVertex2f(x1, y1);
	glVertex2f(x0, y1);

	glEnd();

	glColor4f(0.85f, 0.95f, 1.0f, alpha);

	drawText2D(
		sectionX,
		y0 + 40.0f,
		presentation.workspaceName.c_str(),
		GLUT_BITMAP_HELVETICA_18
	);

	drawText2D(
		sectionX,
		y0 + 70.0f,
		presentation.subLayerLabel.c_str(),
		GLUT_BITMAP_HELVETICA_18
	);

	if (presentation.nodeTrack.visible) {
		// ---------------------------------------------------------
		// GOLD Ver004 Sub-Layer-2 assembly node track.
		// ---------------------------------------------------------
		glColor4f(0.72f, 0.78f, 0.82f, alpha);

		drawText2D(
			sectionX,
			y0 + 100.0f,
			presentation.nodeTrack.activeNodeLabel.c_str(),
			GLUT_BITMAP_HELVETICA_18
		);

		const float starX[4] = {
			x0 + 112.0f,
			x0 + 252.0f,
			x0 + 392.0f,
			x0 + 532.0f
		};

		// ---------------------------------------------------------
		// Assembly rail.
		// ---------------------------------------------------------
		glColor4f(0.72f, 0.78f, 0.82f, 0.72f * alpha);
		glBegin(GL_LINES);

		glVertex2f(
			starX[0] + 8.0f,
			y0 + 137.0f
		);

		glVertex2f(
			starX[3] + 8.0f,
			y0 + 137.0f
		);

		glEnd();

		// ---------------------------------------------------------
		// Node markers.
		// ---------------------------------------------------------
		for (int i = 0; i < presentation.nodeTrack.nodeCount; i++) {

			const bool active = presentation.nodeTrack.activeNode == i;

			if (active) glColor4f(0.45f, 1.0f, 0.65f, alpha);
			else glColor4f(0.55f, 0.62f, 0.68f, alpha);

			// Node marker.
			drawText2D(
				starX[i],
				y0 + 142.0f,
				"*",
				GLUT_BITMAP_HELVETICA_18
			);

			char nodeLabel[32];

			snprintf(
				nodeLabel,
				sizeof(nodeLabel),
				"Node_%d",
				i
			);

			// Node name inherits same active/inactive color.
			drawText2D(
				starX[i] - 18.0f,
				y0 + 168.0f,
				nodeLabel,
				GLUT_BITMAP_HELVETICA_12
			);
		}
	}

	auto drawDivider = [&](float y) {

		glColor4f(0.85f, 0.95f, 1.0f, 0.45f * alpha);
		glBegin(GL_LINES);

		glVertex2f(dividerX0, y);
		glVertex2f(dividerX1, y);

		glEnd();
	};

	auto drawSubRow = [&](float y, const WorkspacePanelRow& row, void* font = GLUT_BITMAP_HELVETICA_18) {
		
		if (row.selected) {

			glColor4f(0.45f, 1.0f, 0.65f, alpha);

			drawText2D(
				labelX - 22.0f,
				y,
				">",
				font
			);
		}
		else {
			switch (row.tone) {
			case WorkspaceStatusTone::Ready:
				glColor4f(0.45f, 1.0f, 0.65f, alpha);
				break;
			case WorkspaceStatusTone::Caution:
				glColor4f(0.95f, 0.82f, 0.30f, alpha);
				break;
			case WorkspaceStatusTone::Warning:
				glColor4f(1.0f, 0.38f, 0.08f, alpha);
				break;
			default:
				glColor4f(0.72f, 0.78f, 0.82f, alpha);
				break;
			}
		}

		string line = row.label;

		if (!row.value.empty()) {

			line += " { ";
			line += row.value;
			line += " }";
		}

		drawText2D(
			labelX,
			y,
			line.c_str(),
			font
		);
	};

	auto drawExplicitTitle = [&](float y,
		const WorkspacePanelSection& section, void* font = GLUT_BITMAP_HELVETICA_18) {
		glColor4f(0.85f, 0.95f, 1.0f, alpha);
		drawText2D(sectionX, y, section.heading.c_str(), font);
	};

	auto drawNote = [&](float y, const string& note) {
		glColor4f(0.72f, 0.78f, 0.82f, alpha);
		drawText2D(sectionX, y, note.c_str(),
			GLUT_BITMAP_HELVETICA_12);
	};

	auto drawInfoRow = [&](float y, const WorkspacePanelRow& row) {
		switch (row.tone) {
		case WorkspaceStatusTone::Ready:
			glColor4f(0.45f, 1.0f, 0.65f, alpha);
			break;
		case WorkspaceStatusTone::Caution:
			glColor4f(0.95f, 0.82f, 0.30f, alpha);
			break;
		case WorkspaceStatusTone::Warning:
			glColor4f(1.0f, 0.50f, 0.25f, alpha);
			break;
		default:
			glColor4f(0.72f, 0.78f, 0.82f, alpha);
			break;
		}
		string line = row.label;
		if (!row.value.empty()) {
			line += " ";
			line += row.value;
		}
		drawText2D(sectionX, y, line.c_str(),
			GLUT_BITMAP_HELVETICA_12);
	};

	auto drawGoldFooter = [&]() {
		drawDivider(y1 - 92.0f);
		glColor4f(0.75f, 0.75f, 0.75f, alpha);
		drawText2D(sectionX, y1 - 58.0f,
			"W/S: Select    A/D: Change value    E: Activate    TAB: Hide    Q: Back",
			GLUT_BITMAP_HELVETICA_12);
		glLineWidth(1.0f);
	};

	using SubLayout = WorkspaceSubLayerPanelLayout;
	const SubLayout explicitLayout = presentation.subLayerPanelLayout;

	if (explicitLayout == SubLayout::SubLinkPreview) {
		// The shared node-track above supplies the mesh-assembly-style rail.
		// Keep all node panels above the footer, including Node_2's seventh row.
		const bool finalPreview = !presentation.nodeTrack.visible;
		if (finalPreview) {
			glColor4f(0.85f, 0.95f, 1.0f, alpha);
			drawText2D(sectionX, y0 + 100.0f, presentation.panelContextLine.c_str(), GLUT_BITMAP_HELVETICA_18);
		}
		const float top = y0 + (finalPreview ? 122.0f : 190.0f);
		const float footer = y1 - (panelHeight >= 760.0f ? 92.0f : 53.0f);
		float units = 0.0f;
		for (const auto& section : presentation.sections)
			units += 1.0f + static_cast<float>(section.rows.size());
		if (!presentation.sections.empty())
			units += 0.75f * static_cast<float>(presentation.sections.size() - 1);
		const float step = std::clamp((footer - top - 16.0f) / (std::max)(11.0f, units), 0.0f, 40.0f);
		void* font = step < 22.0f ? GLUT_BITMAP_HELVETICA_12 : GLUT_BITMAP_HELVETICA_18;
		float y = top;
		drawDivider(y);
		for (size_t i = 0; i < presentation.sections.size(); ++i) {
			const auto& section = presentation.sections[i];
			y += step;
			drawExplicitTitle(y, section, font);
			for (const auto& row : section.rows) {
				y += step;
				drawSubRow(y, row, font);
			}
			if (i + 1 < presentation.sections.size()) {
				y += step * 0.75f;
				drawDivider(y);
			}
		}
		drawDivider(footer);
		drawNote(footer + 21.0f, presentation.footerLine1);
		drawNote(footer + 40.0f, presentation.footerLine2);
		glLineWidth(1.0f);
		return;
	}

	if (explicitLayout == SubLayout::TextureMapCompact) {
		drawDivider(y0 + 105.0f);
		float y = y0 + 145.0f;
		const float infoX = labelX + 28.0f;
		for (const WorkspacePanelSection& section :
			presentation.sections) {
			if (y >= y1 - 132.0f) break;
			glColor4f(0.85f, 0.95f, 1.0f, alpha);
			drawText2D(sectionX, y, section.heading.c_str(),
				GLUT_BITMAP_HELVETICA_18);
			y += 40.0f;
			for (const WorkspacePanelRow& row : section.rows) {
				if (y >= y1 - 126.0f) break;
				const float x = row.subordinate ? infoX : labelX;
				if (row.selectable) {
					if (row.selected) {
						glColor4f(0.45f, 1.0f, 0.65f, alpha);
						drawText2D(x - 22.0f, y, ">",
							GLUT_BITMAP_HELVETICA_18);
					}
					else glColor4f(0.72f, 0.78f, 0.82f, alpha);
				}
				else if (row.emphasized ||
					row.tone == WorkspaceStatusTone::Ready)
					glColor4f(0.45f, 1.0f, 0.65f, alpha);
				else glColor4f(0.72f, 0.78f, 0.82f, alpha);
				string line = row.label;
				if (!row.value.empty()) {
					line += " { ";
					line += row.value;
					line += " }";
				}
				drawText2D(x, y, line.c_str(),
					row.subordinate
					? GLUT_BITMAP_HELVETICA_12
					: GLUT_BITMAP_HELVETICA_18);
				y += row.subordinate ? 24.0f : 34.0f;
			}
			drawDivider(y + 4.0f);
			y += 28.0f;
		}
		drawDivider(y1 - 92.0f);
		glColor4f(0.75f, 0.75f, 0.75f, alpha);
		drawText2D(sectionX, y1 - 58.0f,
			presentation.footerLine1.c_str(),
			GLUT_BITMAP_HELVETICA_12);
		if (!presentation.footerLine2.empty()) {
			glColor4f(0.85f, 0.95f, 1.0f, alpha);
			drawText2D(sectionX, y1 - 34.0f,
				presentation.footerLine2.c_str(),
				GLUT_BITMAP_HELVETICA_12);
		}
		glLineWidth(1.0f);
		return;
	}

	// GOLD Sub-Layer 2/3 coordinates. The workspace selects a
	// semantic layout; ViewPort remains responsible for geometry.
	if (explicitLayout == SubLayout::MarchingCubesReport &&
		presentation.sections.size() >= 4) {
		if (!presentation.panelContextLine.empty()) {
			glColor4f(0.72f, 0.78f, 0.82f, alpha);
			drawText2D(sectionX, y0 + 108.0f,
				presentation.panelContextLine.c_str(),
				GLUT_BITMAP_HELVETICA_18);
		}
		drawExplicitTitle(y0 + 140.0f, presentation.sections[0]);
		const auto& reportRows = presentation.sections[0].rows;
		for (size_t i = 0; i < reportRows.size() && i < 4; ++i)
			drawInfoRow(y0 + 166.0f + 22.0f * static_cast<float>(i),
				reportRows[i]);
		drawDivider(y0 + 254.0f);

		drawExplicitTitle(y0 + 292.0f, presentation.sections[1]);
		if (presentation.sections[1].rows.size() >= 3) {
			drawSubRow(y0 + 334.0f, presentation.sections[1].rows[0]);
			drawSubRow(y0 + 376.0f, presentation.sections[1].rows[1]);
			drawSubRow(y0 + 418.0f, presentation.sections[1].rows[2]);
		}
		drawDivider(y0 + 454.0f);

		drawExplicitTitle(y0 + 494.0f, presentation.sections[2]);
		if (!presentation.sections[2].rows.empty())
			drawSubRow(y0 + 536.0f, presentation.sections[2].rows[0]);
		drawDivider(y0 + 572.0f);

		drawExplicitTitle(y0 + 612.0f, presentation.sections[3]);
		if (!presentation.sections[3].rows.empty())
			drawSubRow(y0 + 654.0f, presentation.sections[3].rows[0]);
		drawGoldFooter();
		return;
	}

	if (explicitLayout != SubLayout::Automatic &&
		explicitLayout != SubLayout::AssemblyPreview) {
		drawDivider(y0 + 190.0f);

		if (explicitLayout == SubLayout::AssemblyEditVolume0 &&
			presentation.sections.size() >= 4) {
			drawExplicitTitle(y0 + 224.0f, presentation.sections[0]);
			drawExplicitTitle(y0 + 258.0f, presentation.sections[1]);
			if (!presentation.sections[1].rows.empty())
				drawSubRow(y0 + 298.0f, presentation.sections[1].rows[0]);
			drawDivider(y0 + 328.0f);
			drawExplicitTitle(y0 + 364.0f, presentation.sections[2]);
			if (!presentation.sections[2].rows.empty())
				drawSubRow(y0 + 404.0f, presentation.sections[2].rows[0]);
			drawDivider(y0 + 434.0f);
			drawExplicitTitle(y0 + 470.0f, presentation.sections[3]);
			if (presentation.sections[3].rows.size() >= 2) {
				drawSubRow(y0 + 510.0f, presentation.sections[3].rows[0]);
				drawSubRow(y0 + 550.0f, presentation.sections[3].rows[1]);
			}
			if (!presentation.sections[3].notes.empty())
				drawNote(y0 + 636.0f, presentation.sections[3].notes[0]);
		}
		else if ((explicitLayout == SubLayout::AssemblyEditTargetVolume0 ||
			explicitLayout == SubLayout::AssemblyEditTargetVolume1) &&
			presentation.sections.size() >= 3) {
			drawExplicitTitle(y0 + 224.0f, presentation.sections[0]);
			if (presentation.sections[0].rows.size() >= 2) {
				drawSubRow(y0 + 266.0f, presentation.sections[0].rows[0]);
				drawSubRow(y0 + 306.0f, presentation.sections[0].rows[1]);
			}
			drawDivider(y0 + 342.0f);
			drawExplicitTitle(y0 + 382.0f, presentation.sections[1]);
			if (!presentation.sections[1].rows.empty())
				drawSubRow(y0 + 424.0f, presentation.sections[1].rows[0]);
			drawDivider(y0 + 460.0f);
			drawExplicitTitle(y0 + 500.0f, presentation.sections[2]);
			if (explicitLayout == SubLayout::AssemblyEditTargetVolume0 &&
				presentation.sections[2].rows.size() >= 2) {
				drawSubRow(y0 + 542.0f, presentation.sections[2].rows[0]);
				drawSubRow(y0 + 584.0f, presentation.sections[2].rows[1]);
				if (!presentation.sections[2].notes.empty())
					drawNote(y0 + 678.0f, presentation.sections[2].notes[0]);
			}
			else {
				if (!presentation.sections[2].rows.empty())
					drawSubRow(y0 + 542.0f, presentation.sections[2].rows[0]);
				if (!presentation.sections[2].notes.empty())
					drawNote(y0 + 604.0f, presentation.sections[2].notes[0]);
				if (presentation.sections[2].notes.size() >= 2)
					drawNote(y0 + 626.0f, presentation.sections[2].notes[1]);
			}
		}
		else if (explicitLayout == SubLayout::AssemblyOffsetVolume0 &&
			presentation.sections.size() >= 2) {
			drawExplicitTitle(y0 + 230.0f, presentation.sections[0]);
			if (presentation.sections[0].rows.size() >= 2) {
				drawSubRow(y0 + 272.0f, presentation.sections[0].rows[0]);
				drawSubRow(y0 + 314.0f, presentation.sections[0].rows[1]);
			}
			drawDivider(y0 + 350.0f);
			drawExplicitTitle(y0 + 390.0f, presentation.sections[1]);
			if (presentation.sections[1].rows.size() >= 2) {
				drawSubRow(y0 + 432.0f, presentation.sections[1].rows[0]);
				drawSubRow(y0 + 480.0f, presentation.sections[1].rows[1]);
			}
		}
		else if ((explicitLayout == SubLayout::AssemblyOffsetTargetVolume0 ||
			explicitLayout == SubLayout::AssemblyOffsetTargetVolume1) &&
			presentation.sections.size() >= 3) {
			drawExplicitTitle(y0 + 230.0f, presentation.sections[0]);
			if (!presentation.sections[0].rows.empty())
				drawSubRow(y0 + 272.0f, presentation.sections[0].rows[0]);
			drawDivider(y0 + 310.0f);
			drawExplicitTitle(y0 + 350.0f, presentation.sections[1]);
			if (presentation.sections[1].rows.size() >= 2) {
				drawSubRow(y0 + 392.0f, presentation.sections[1].rows[0]);
				drawSubRow(y0 + 434.0f, presentation.sections[1].rows[1]);
			}
			drawDivider(y0 + 472.0f);
			drawExplicitTitle(y0 + 512.0f, presentation.sections[2]);
			if (!presentation.sections[2].rows.empty())
				drawSubRow(y0 + 554.0f, presentation.sections[2].rows[0]);
			if (explicitLayout == SubLayout::AssemblyOffsetTargetVolume0 &&
				presentation.sections.size() >= 4) {
				drawDivider(y0 + 592.0f);
				drawExplicitTitle(y0 + 632.0f, presentation.sections[3]);
				if (presentation.sections[3].rows.size() >= 2) {
					drawSubRow(y0 + 674.0f, presentation.sections[3].rows[0]);
					drawSubRow(y0 + 716.0f, presentation.sections[3].rows[1]);
				}
			}
			else {
				if (!presentation.sections[2].notes.empty())
					drawNote(y0 + 620.0f, presentation.sections[2].notes[0]);
				if (presentation.sections[2].notes.size() >= 2)
					drawNote(y0 + 642.0f, presentation.sections[2].notes[1]);
			}
		}
		else if (explicitLayout == SubLayout::AssemblyApply &&
			presentation.sections.size() >= 2) {
			drawExplicitTitle(y0 + 230.0f, presentation.sections[0]);
			if (!presentation.sections[0].rows.empty())
				drawSubRow(y0 + 282.0f, presentation.sections[0].rows[0]);
			drawDivider(y0 + 326.0f);
			drawExplicitTitle(y0 + 366.0f, presentation.sections[1]);
			if (presentation.sections[1].rows.size() >= 2) {
				drawSubRow(y0 + 408.0f, presentation.sections[1].rows[0]);
				drawSubRow(y0 + 450.0f, presentation.sections[1].rows[1]);
			}
		}

		drawGoldFooter();
		return;
	}

	const bool renderingSetupLayout =
		presentation.sections.size() >= 4 &&
		presentation.sections[0].rows.size() >= 1 &&
		presentation.sections[1].rows.size() >= 1 &&
		presentation.sections[2].rows.size() >= 2 &&
		presentation.sections[3].rows.size() >= 2;

	const bool collisionSetupLayout =
		presentation.sections.size() >= 4 &&
		presentation.sections[0].rows.size() >= 1 &&
		presentation.sections[1].rows.size() >= 1 &&
		presentation.sections[2].rows.size() >= 2 &&
		presentation.sections[3].rows.size() >= 1;

	// The preview has its own row counts. The common header already drew the node track.
	if (explicitLayout == SubLayout::AssemblyPreview && presentation.sections.size() == 4) {
		const auto& sections = presentation.sections;
		const float footer = y1 - (panelHeight >= 760 ? 92.0f : 53.0f);
		const float top = y0 + 190.0f;
		const float gap = std::clamp((footer - top) / 17.0f, 18.0f, 37.0f);
		const bool compact = footer - top < 17 * 18.0f;
		float y = top;
		drawDivider(y);
		for (size_t i = 0; i < sections.size(); ++i) {
			const auto& section = sections[i];
			if (!compact) {
				y += gap;
				drawExplicitTitle(y, section);
			}
			for (const auto& row : section.rows) {
				y += compact ? std::clamp((footer - top - 56.0f) / 5, 19.0f, 36.0f) : gap;
				drawSubRow(y, row);
			}
			if (i == 1) {
				for (const auto& note : section.notes) {
					y += 19.0f;
					drawNote(y, fitModalText(note, dividerX1 - sectionX, GLUT_BITMAP_HELVETICA_12));
				}
			}
			if (!compact && i + 1 < sections.size()) {
				y += gap * 0.85f;
				drawDivider(y);
			}
		}
		drawDivider(footer);
		drawNote(footer + 30.0f, presentation.runtimeStatus.helpLine);
		glLineWidth(1.0f);
		return;
	}

	// =========================================================
	// GOLD SUB-LAYER 1 — RENDERING SETUP
	// =========================================================
	if (renderingSetupLayout) {

		auto drawSectionTitle =
			[&](float y, const WorkspacePanelSection& section) {

			glColor4f(0.85f, 0.95f, 1.0f, alpha);

			drawText2D(
				sectionX,
				y,
				section.heading.c_str(),
				GLUT_BITMAP_HELVETICA_18
			);
		};

		drawDivider(y0 + 105.0f);

		// =====================================================
		// Render Source
		// =====================================================
		drawSectionTitle(
			y0 + 145.0f,
			presentation.sections[0]
		);

		drawSubRow(
			y0 + 185.0f,
			presentation.sections[0].rows[0]
		);

		drawDivider(y0 + 220.0f);

		// =====================================================
		// Mesh Scale Bound
		// =====================================================
		drawSectionTitle(
			y0 + 260.0f,
			presentation.sections[1]
		);

		drawSubRow(
			y0 + 300.0f,
			presentation.sections[1].rows[0]
		);

		drawDivider(y0 + 335.0f);

		// =====================================================
		// Debug Presentation
		// =====================================================
		drawSectionTitle(
			y0 + 375.0f,
			presentation.sections[2]
		);

		drawSubRow(
			y0 + 415.0f,
			presentation.sections[2].rows[0]
		);

		drawSubRow(
			y0 + 457.0f,
			presentation.sections[2].rows[1]
		);

		drawDivider(y0 + 492.0f);

		// =====================================================
		// Next / Previous Sub-Layer
		// =====================================================
		drawSectionTitle(
			y0 + 532.0f,
			presentation.sections[3]
		);

		drawSubRow(
			y0 + 574.0f,
			presentation.sections[3].rows[0]
		);

		drawSubRow(
			y0 + 616.0f,
			presentation.sections[3].rows[1]
		);

		if (presentation.sections[3].rows.size() >= 3) {
			drawSubRow(
				y0 + 658.0f,
				presentation.sections[3].rows[2]
			);
		}

		// =====================================================
		// Footer
		// =====================================================
		drawDivider(y1 - 92.0f);
		glColor4f(0.75f, 0.75f, 0.75f, alpha);

		drawText2D(
			sectionX,
			y1 - 58.0f,
			"W/S: Select    A/D: Change value    "
			"E: Activate    TAB: Hide    Q: Back",
			GLUT_BITMAP_HELVETICA_12
		);

		glLineWidth(1.0f);
		return;
	}

	// =========================================================
	// GOLD SUB-LAYER 2 — TEMP SAFE RENDER
	// =========================================================
	if (!collisionSetupLayout) {

		float y = y0 + 145.0f;

		drawDivider(y0 + 105.0f);

		for (const WorkspacePanelSection& section :
			presentation.sections) {

			if (y >= y1 - 145.0f) {

				break;
			}

			// -------------------------------------------------
			// Section title
			// -------------------------------------------------
			glColor4f(0.85f, 0.95f, 1.0f, alpha);

			drawText2D(
				sectionX,
				y,
				section.heading.c_str(),
				GLUT_BITMAP_HELVETICA_18
			);

			y += 42.0f;

			// -------------------------------------------------
			// Rows
			// -------------------------------------------------
			for (const WorkspacePanelRow& row :
				section.rows) {

				if (y >= y1 - 145.0f) {

					break;
				}

				drawSubRow(y, row);

				y += 42.0f;
			}

			drawDivider(y + 4.0f);

			y += 40.0f;
		}


		// -----------------------------------------------------
		// Footer
		// -----------------------------------------------------
		drawDivider(y1 - 92.0f);

		glColor4f(0.75f, 0.75f, 0.75f, alpha);

		drawText2D(
			sectionX,
			y1 - 58.0f,
			"W/S: Select    A/D: Change value    "
			"E: Activate    TAB: Hide    Q: Back",
			GLUT_BITMAP_HELVETICA_12
		);

		glLineWidth(1.0f);
		return;
	}

	// =========================================================
	// GOLD SUB-LAYER 0 — COLLISION SETUP
	// =========================================================
	drawDivider(y0 + 105.0f);

	// =========================================================
	// SECTION 0 — Particle Object
	// =========================================================
	glColor4f(0.85f, 0.95f, 1.0f, alpha);

	drawText2D(
		sectionX,
		y0 + 145.0f,
		presentation.sections[0].heading.c_str(),
		GLUT_BITMAP_HELVETICA_18
	);

	drawSubRow(
		y0 + 185.0f,
		presentation.sections[0].rows[0]
	);

	drawDivider(y0 + 225.0f);

	// =========================================================
	// SECTION 1 — Collision Proxy
	// =========================================================
	glColor4f(0.85f, 0.95f, 1.0f, alpha);

	drawText2D(
		sectionX,
		y0 + 265.0f,
		presentation.sections[1].heading.c_str(),
		GLUT_BITMAP_HELVETICA_18
	);

	drawSubRow(
		y0 + 307.0f,
		presentation.sections[1].rows[0]
	);

	const bool sphereAvailable =
		presentation.sections[1].rows[0].value == "SPHERE";

	if (sphereAvailable) {

		glColor4f(0.45f, 1.0f, 0.65f, alpha);

		drawText2D(
			sectionX,
			y0 + 347.0f,
			"SPHERE COLLISION PROXY AVAILABLE",
			GLUT_BITMAP_HELVETICA_12
		);
	}
	else {

		glColor4f(0.72f, 0.78f, 0.82f, alpha);

		drawText2D(
			sectionX,
			y0 + 347.0f,
			"SELECTED COLLISION PROXY RESERVED",
			GLUT_BITMAP_HELVETICA_12
		);
	}

	drawDivider(y0 + 385.0f);

	// =========================================================
	// SECTION 2 — Static Particle Asset
	// =========================================================
	glColor4f(0.85f, 0.95f, 1.0f, alpha);

	drawText2D(
		sectionX,
		y0 + 425.0f,
		presentation.sections[2].heading.c_str(),
		GLUT_BITMAP_HELVETICA_18
	);

	drawSubRow(
		y0 + 467.0f,
		presentation.sections[2].rows[0]
	);

	drawSubRow(
		y0 + 509.0f,
		presentation.sections[2].rows[1]
	);

	drawDivider(y0 + 544.0f);

	// =========================================================
	// SECTION 3 — Next Sub-Layer
	// =========================================================
	glColor4f(0.85f, 0.95f, 1.0f, alpha);

	drawText2D(
		sectionX,
		y0 + 584.0f,
		presentation.sections[3].heading.c_str(),
		GLUT_BITMAP_HELVETICA_18
	);

	drawSubRow(
		y0 + 626.0f,
		presentation.sections[3].rows[0]
	);

	drawDivider(y1 - 92.0f);
	glColor4f(0.75f, 0.75f, 0.75f, alpha);

	drawText2D(
		sectionX,
		y1 - 58.0f,
		"W/S: Select    A/D: Change value    "
		"E: Activate    TAB: Hide    Q: Back",
		GLUT_BITMAP_HELVETICA_12
	);

	glLineWidth(1.0f);
}

namespace {
int bitmapWidth(const string& text, void* font) {
	return glutBitmapLength(font, reinterpret_cast<const unsigned char*>(text.c_str()));
}

// Keep both ends of long names visible, including distinguishing version suffixes.
string fitModalText(const string& text, float width, void* font) {
	if (bitmapWidth(text, font) <= width) return text;
	int room = static_cast<int>(width) - bitmapWidth("...", font);
	if (room < 0) return {};
	size_t left = 0, right = text.size();
	while (left < right) {
		const bool front = left <= text.size() - right;
		const unsigned char c = text[front ? left : right - 1];
		room -= glutBitmapWidth(font, c);
		if (room < 0) break;
		if (front) ++left;
		else --right;
	}
	return text.substr(0, left) + "..." + text.substr(right);
}

// The log font is proportional. Prefer path separators and spaces, but split
// even a single long filename if it is wider than the inset.
void wrapModalText(const string& text, float width, vector<string>& lines) {
	size_t start = 0;
	do {
		size_t end = start, split = start;
		int pixels = 0;
		while (end < text.size() && text[end] != '\n') {
			const unsigned char c = text[end];
			pixels += glutBitmapWidth(GLUT_BITMAP_HELVETICA_12, c);
			if (pixels > width && end > start) break;
			++end;
			if (c == ' ' || c == '/' || c == '\\') split = end;
		}
		if (end < text.size() && text[end] != '\n' && split > start) end = split;
		lines.push_back(text.substr(start, end - start));
		start = end;
		if (start < text.size() && text[start] == '\n') ++start;
	} while (start < text.size());
}
} // namespace

void ViewPort::drawAssetList(const ObjExportPanelData& data,
	float left, float top, float right, float bottom) {
	const int count = static_cast<int>(data.assets.size());
	void* smallFont = GLUT_BITMAP_HELVETICA_12;
	if (count == 0) {
		glColor4f(1.0f, 0.65f, 0.25f, 1.0f);
		drawText2D(left, top + 26, "No valid VSPA bundles found.", smallFont);
		return;
	}

	const int selected = clamp(data.selectedIndex, 0, count - 1);
	const float width = right - left;
	const float nameX = left + 20;
	const float statusX = right - max(54.0f, width * 0.14f);
	const float sourceX = statusX - max(74.0f, width * 0.18f);
	const bool showStatus = width >= 360;
	const float sourceColumn = showStatus ? sourceX : statusX;
	const float nameWidth = sourceColumn - nameX - 12;
	void* nameFont = width >= 560 ? GLUT_BITMAP_HELVETICA_18 : smallFont;
	auto separator = [&](float y) {
		glColor4f(0.48f, 0.58f, 0.64f, 0.52f);
		glBegin(GL_LINES);
		glVertex2f(left, y);
		glVertex2f(right, y);
		glEnd();
	};

	glColor4f(0.62f, 0.70f, 0.75f, 1.0f);
	drawText2D(nameX, top + 24, "ASSET NAME", smallFont);
	drawText2D(sourceColumn, top + 24, "SOURCE", smallFont);
	if (showStatus) drawText2D(statusX, top + 24, "STATUS", smallFont);
	separator(top + 36);

	const bool showPath = bottom - top >= 150;
	const float listBottom = showPath ? bottom - 76 : bottom;
	const int capacity = max(1, static_cast<int>((listBottom - top - 44) / 28));
	const int first = clamp(selected - capacity / 2, 0, max(0, count - capacity));
	const int last = min(count, first + capacity);
	for (int i = first; i < last; ++i) {
		const auto& row = data.assets[i];
		const float y = top + 60 + 28 * (i - first);
		if (i == selected) {
			glColor4f(0.15f, 0.75f, 0.45f, 0.13f);
			glRectf(left - 6, y - 19, right + 6, y + 7);
			glColor4f(0.45f, 1.0f, 0.65f, 1.0f);
			drawText2D(left, y, ">", nameFont);
		}
		else glColor4f(0.72f, 0.80f, 0.84f, 1.0f);
		drawText2D(nameX, y, fitModalText(row.name, nameWidth, nameFont).c_str(), nameFont);
		drawText2D(sourceColumn, y - 1, row.source.c_str(), smallFont);
		if (showStatus) drawText2D(statusX, y - 1, row.status.c_str(), smallFont);
	}

	if (showPath) {
		separator(listBottom);
		glColor4f(0.62f, 0.70f, 0.75f, 1.0f);
		drawText2D(left, listBottom + 22, "SELECTED MANIFEST", smallFont);
		glColor4f(0.80f, 0.88f, 0.92f, 1.0f);
		vector<string> lines;
		const auto& path = data.assets[selected].manifest;
		wrapModalText(path, width, lines);
		if (lines.size() > 2) {
			// Preserve the filename when a deep folder hierarchy needs more than two lines.
			lines[1] = fitModalText(path.substr(lines[0].size()), width, smallFont);
		}
		drawText2D(left, listBottom + 43, lines[0].c_str(), smallFont);
		if (lines.size() > 1)
			drawText2D(left, listBottom + 61, lines[1].c_str(), smallFont);
	}
}

void ViewPort::drawReferenceAction(WorkspaceReferenceAction action) {
	const float cx = m_windowWidth * 0.5f;
	const float cy = m_windowHeight * 0.5f;
	const float halfWidth = min(218.0f, cx - 10.0f);
	if (halfWidth < 80.0f || cy < 84.0f) return;

	glUseProgram(0);
	glDisable(GL_TEXTURE_2D);
	glDisable(GL_DEPTH_TEST);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glColor4f(0, 0, 0, 0.58f);
	glRectf(0, 0, cx * 2, cy * 2);
	auto box = [](float x, float y, float w, float h) {
		glBegin(GL_LINE_LOOP);
		glVertex2f(x - w, y - h);
		glVertex2f(x + w, y - h);
		glVertex2f(x + w, y + h);
		glVertex2f(x - w, y + h);
		glEnd();
	};
	auto centered = [&](float x, float y, const string& text, void* font) {
		drawText2D(x - bitmapWidth(text, font) * 0.5f, y, text.c_str(), font);
	};

	glColor4f(0.015f, 0.028f, 0.045f, 0.98f);
	glRectf(cx - halfWidth, cy - 80, cx + halfWidth, cy + 80);
	glLineWidth(1.5f);
	glColor4f(0.82f, 0.95f, 1.0f, 1.0f);
	box(cx, cy, halfWidth, 80);
	glLineWidth(1.0f);
	void* font = halfWidth < 130 ? GLUT_BITMAP_HELVETICA_12 : GLUT_BITMAP_HELVETICA_18;
	centered(cx, cy - 43, "REFERENCE MODEL", font);

	const float w = (halfWidth - 28) * 0.5f;
	auto choice = [&](float x, const char* label, bool selected) {
		if (selected) {
			glColor4f(0.45f, 1.0f, 0.65f, 0.12f);
			glRectf(x - w, cy - 20, x + w, cy + 24);
			glColor4f(0.45f, 1.0f, 0.65f, 1.0f);
		}
		else glColor4f(0.72f, 0.78f, 0.82f, 0.70f);
		box(x, cy + 2, w, 22);
		centered(x, cy + 8, label, font);
	};
	choice(cx - w - 7, "LOAD", action == WorkspaceReferenceAction::Load);
	choice(cx + w + 7, "CLEAR", action == WorkspaceReferenceAction::Clear);
	glColor4f(0.72f, 0.78f, 0.82f, 1.0f);
	centered(cx, cy + 56, halfWidth < 130 ? "A/D    E: OK    Q: Back" :
		"A/D: Select    E: Confirm    Q: Cancel", GLUT_BITMAP_HELVETICA_12);
}

void ViewPort::drawObjExportPanel(const ObjExportPanelData& data) {
	if (data.mode == ObjExportPanelMode::HIDDEN) return;

	const float screenW = static_cast<float>(m_windowWidth);
	const float screenH = static_cast<float>(m_windowHeight);

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_TEXTURE_2D);
	glUseProgram(0);

	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	// ---------------------------------------------------------
	// Full-screen modal veil.
	// ---------------------------------------------------------
	glColor4f(0.0f, 0.0f, 0.0f, 0.68f);

	glBegin(GL_QUADS);
	glVertex2f(0.0f, 0.0f);
	glVertex2f(screenW, 0.0f);
	glVertex2f(screenW, screenH);
	glVertex2f(0.0f, screenH);
	glEnd();

	const bool confirmation =
		data.mode == ObjExportPanelMode::CONFIRM;
	const bool nameEntry =
		data.mode == ObjExportPanelMode::NAME_ENTRY;
	const bool compactDialog = confirmation || nameEntry;

	const float panelW =
		compactDialog
		? 580.0f
		: min(1120.0f, max(screenW - 100.0f, screenW * 0.90f));

	const float panelH =
		compactDialog
		? 280.0f
		: min(660.0f, max(screenH - 100.0f, screenH * 0.86f));

	const float x0 = 0.5f * (screenW - panelW);
	const float y0 = 0.5f * (screenH - panelH);

	const float x1 = x0 + panelW;
	const float y1 = y0 + panelH;

	// ---------------------------------------------------------
	// Main modal body.
	// ---------------------------------------------------------
	glColor4f(0.015f, 0.028f, 0.045f, 0.97f);

	glBegin(GL_QUADS);
	glVertex2f(x0, y0);
	glVertex2f(x1, y0);
	glVertex2f(x1, y1);
	glVertex2f(x0, y1);
	glEnd();

	glLineWidth(1.5f);
	glColor4f(0.82f, 0.95f, 1.0f, 0.96f);

	glBegin(GL_LINE_LOOP);
	glVertex2f(x0, y0);
	glVertex2f(x1, y0);
	glVertex2f(x1, y1);
	glVertex2f(x0, y1);
	glEnd();

	const float textX = x0 + 38.0f;

	if (nameEntry) {
		glColor4f(0.85f, 0.95f, 1.0f, 1.0f);
		drawText2D(textX, y0 + 52.0f,
			data.titleText.empty() ? "VITRUGEN STATIC PARTICLE SAVE AS"
			: data.titleText.c_str(), GLUT_BITMAP_HELVETICA_18);

		glColor4f(0.72f, 0.78f, 0.82f, 1.0f);
		drawText2D(textX, y0 + 94.0f,
			data.promptText.empty() ? "STATIC PARTICLE ASSET NAME"
			: data.promptText.c_str(), GLUT_BITMAP_HELVETICA_18);

		glColor4f(0.45f, 1.0f, 0.65f, 1.0f);
		const string entry = "> NAME { " + data.inputText + "_ }";
		drawText2D(textX, y0 + 146.0f, entry.c_str(),
			GLUT_BITMAP_HELVETICA_18);

		if (!data.statusText.empty()) {
			glColor4f(0.72f, 0.78f, 0.82f, 1.0f);
			drawText2D(textX, y0 + 184.0f, data.statusText.c_str(),
				GLUT_BITMAP_HELVETICA_12);
		}

		glColor4f(0.62f, 0.68f, 0.72f, 1.0f);
		drawText2D(textX, y1 - 34.0f,
			"Type asset name    ENTER: Continue    ESC: Cancel",
			GLUT_BITMAP_HELVETICA_12);
		glLineWidth(1.0f);
		return;
	}

	// =========================================================
	// Confirmation dialog
	// =========================================================
	if (confirmation) {

		glColor4f(0.85f, 0.95f, 1.0f, 1.0f);
		drawText2D(
			textX,
			y0 + 52.0f,
			data.titleText.empty() ? "VITRUGEN OBJ EXPORT" : data.titleText.c_str(),
			GLUT_BITMAP_HELVETICA_18
		);

		glColor4f(0.72f, 0.78f, 0.82f, 1.0f);
		drawText2D(
			textX,
			y0 + 94.0f,
			data.confirmText.empty() ? "Confirm Export .OBJ?" : data.confirmText.c_str(),
			GLUT_BITMAP_HELVETICA_18
		);

		auto drawChoice =
			[&](float y, bool active, const char* text) {

			if (active) {

				glColor4f(0.45f, 1.0f, 0.65f, 1.0f);
				drawText2D(
					textX,
					y,
					">",
					GLUT_BITMAP_HELVETICA_18
				);
			}
			else {

				glColor4f(0.72f, 0.78f, 0.82f, 1.0f);
			}

			drawText2D(
				textX + 28.0f,
				y,
				text,
				GLUT_BITMAP_HELVETICA_18
			);
		};

		drawChoice(
			y0 + 142.0f,
			data.yesSelected,
			"[1] Yes"
		);

		drawChoice(
			y0 + 182.0f,
			!data.yesSelected,
			"[2] No"
		);

		glColor4f(0.62f, 0.68f, 0.72f, 1.0f);
		drawText2D(
			textX,
			y1 - 34.0f,
			"W/S or A/D: Select    E: Activate    Q: Cancel",
			GLUT_BITMAP_HELVETICA_12
		);

		glLineWidth(1.0f);
		return;
	}

	// =========================================================
	// Asset selection and progress share the same inset console.
	// =========================================================
	const bool selecting = data.mode == ObjExportPanelMode::SELECT;
	const char* phase = data.mode == ObjExportPanelMode::FAILED ? "STATUS: OPERATION FAILED" :
		data.mode == ObjExportPanelMode::COMPLETE ? "STATUS: COMPLETE" : "STATUS: PROCESSING";
	const float textWidth = panelW - 76.0f;
	void* smallFont = GLUT_BITMAP_HELVETICA_12;
	void* heading = textWidth >= 400 ? GLUT_BITMAP_HELVETICA_18 : smallFont;
	const string title = !data.titleText.empty() ? data.titleText :
		selecting ? "VITRUGEN STATIC PARTICLE LOAD" : "VITRUGEN OBJ EXPORT PIPELINE";
	glColor4f(0.85f, 0.95f, 1.0f, 1.0f);
	if (panelW < 340 || panelH < 280) {
		// Keep the current selection visible even when there is no room for the list.
		float y = y0 + 24;
		auto compactLine = [&](const string& value) {
			if (y + 6 <= y1)
				drawText2D(x0 + 12, y, fitModalText(value, panelW - 24, smallFont).c_str(), smallFont);
			y += 24;
		};
		if (panelH >= 104) compactLine(title);
		if (selecting) {
			if (data.assets.empty()) compactLine("No valid VSPA bundles found.");
			else {
				const int count = static_cast<int>(data.assets.size());
				const int selected = clamp(data.selectedIndex, 0, count - 1);
				glColor4f(0.45f, 1.0f, 0.65f, 1.0f);
				compactLine("> " + data.assets[selected].name);
				glColor4f(0.72f, 0.80f, 0.84f, 1.0f);
				if (panelH >= 104) compactLine(data.assets[selected].manifest);
			}
			compactLine(data.assets.empty() ? "Q: Cancel" : "W/S: Select    E: Load    Q: Cancel");
		}
		else {
			compactLine(phase);
			compactLine(data.statusText);
		}
		glLineWidth(1.0f);
		return;
	}
	drawText2D(textX, y0 + 44, fitModalText(title, textWidth, heading).c_str(), heading);

	if (selecting) {
		const int count = static_cast<int>(data.assets.size());
		const int current = count ? clamp(data.selectedIndex, 0, count - 1) + 1 : 0;
		const string counter = to_string(current) + " / " + to_string(count);
		const float counterX = x1 - 38 - bitmapWidth(counter, smallFont);
		glColor4f(0.62f, 0.70f, 0.75f, 1.0f);
		const char* subtitle = textWidth >= 500
			? "Valid VSPA bundles under INPUTS and OUTPUT/STATIC_PARTICLES"
			: "Valid VSPA bundles";
		drawText2D(textX, y0 + 74, subtitle, smallFont);
		drawText2D(counterX, y0 + 74, counter.c_str(), smallFont);
	}
	else {
		glColor4f(0.95f, 0.82f, 0.30f, 1.0f);
		if (data.mode == ObjExportPanelMode::COMPLETE) {
			glColor4f(0.45f, 1.0f, 0.65f, 1.0f);
		}
		else if (data.mode == ObjExportPanelMode::FAILED) {
			glColor4f(1.0f, 0.35f, 0.22f, 1.0f);
		}
		drawText2D(textX, y0 + 74, phase, smallFont);
	}

	// ---------------------------------------------------------
	// Console-style output window.
	// ---------------------------------------------------------
	const float consoleX0 = x0 + 34.0f;
	const float consoleY0 = y0 + 98.0f;
	const float consoleX1 = x1 - 34.0f;
	const float consoleY1 = y1 - (selecting ? 72.0f : 142.0f);

	glColor4f(0.005f, 0.010f, 0.016f, 0.92f);

	glBegin(GL_QUADS);
	glVertex2f(consoleX0, consoleY0);
	glVertex2f(consoleX1, consoleY0);
	glVertex2f(consoleX1, consoleY1);
	glVertex2f(consoleX0, consoleY1);
	glEnd();

	glColor4f(0.48f, 0.58f, 0.64f, 0.92f);

	glBegin(GL_LINE_LOOP);
	glVertex2f(consoleX0, consoleY0);
	glVertex2f(consoleX1, consoleY0);
	glVertex2f(consoleX1, consoleY1);
	glVertex2f(consoleX0, consoleY1);
	glEnd();

	// Overlay coordinates start at the top left. OpenGL scissors start at the bottom left.
	glPushAttrib(GL_SCISSOR_BIT);
	glEnable(GL_SCISSOR_TEST);
	glScissor(static_cast<int>(consoleX0 + 2), static_cast<int>(screenH - consoleY1 + 2),
		static_cast<int>(consoleX1 - consoleX0 - 4), static_cast<int>(consoleY1 - consoleY0 - 4));
	glLineWidth(1.0f);
	const float left = consoleX0 + 16, right = consoleX1 - 16;
	if (selecting) {
		drawAssetList(data, left, consoleY0, right, consoleY1);
	}
	else {
		const int capacity = max(1, static_cast<int>((consoleY1 - consoleY0 - 16) / 20));
		const int count = static_cast<int>(data.logLines.size());
		vector<string> lines;
		for (int i = max(0, count - capacity); i < count; ++i)
			wrapModalText(data.logLines[i], right - left, lines);
		glColor4f(0.72f, 0.82f, 0.86f, 1.0f);
		float y = consoleY0 + 24;
		for (int i = max(0, static_cast<int>(lines.size()) - capacity);
			i < static_cast<int>(lines.size()); ++i, y += 20)
			drawText2D(left, y, lines[i].c_str(), smallFont);
	}
	glPopAttrib();

	if (selecting) {
		glColor4f(0.62f, 0.68f, 0.72f, 1.0f);
		const char* controls = data.assets.empty() ? "Q: Cancel" : textWidth < 340
			? "W/S: Select    E: Load    Q: Cancel"
			: "W/S: Select    E: Load selected asset    Q: Cancel";
		drawText2D(textX, y1 - 34, controls, smallFont);
		return;
	}

	// ---------------------------------------------------------
	// Progress bar.
	//
	// Twenty slash characters:
	//     one slash = five percent.
	// ---------------------------------------------------------
	const int progress =
		max(0, min(100, data.progressPercent));

	const int filledSlashes = progress / 5;

	const float progressY = y1 - 92.0f;

	glColor4f(0.82f, 0.90f, 0.94f, 1.0f);

	drawText2D(
		textX,
		progressY,
		"Loading:",
		GLUT_BITMAP_HELVETICA_18
	);

	float slashX = textX + 92.0f;

	const float slashAdvance =
		static_cast<float>(glutBitmapWidth(GLUT_BITMAP_HELVETICA_18, '/'));

	for (int i = 0; i < 20; i++) {

		if (i < filledSlashes) {
			glColor4f(0.30f, 1.0f, 0.55f, 1.0f);
		}
		else {
			glColor4f(0.80f, 0.86f, 0.90f, 0.82f);
		}

		drawText2D(
			slashX,
			progressY,
			"/",
			GLUT_BITMAP_HELVETICA_18
		);

		slashX += slashAdvance;
	}

	char percentText[32];

	snprintf(
		percentText,
		sizeof(percentText),
		" %d%%",
		progress
	);

	glColor4f(0.85f, 0.95f, 1.0f, 1.0f);

	drawText2D(
		slashX + 8.0f,
		progressY,
		percentText,
		GLUT_BITMAP_HELVETICA_18
	);

	// ---------------------------------------------------------
	// Spinner/status line.
	// ---------------------------------------------------------
	const char spinnerFrames[4] = {
		'/',
		'-',
		'\\',
		'-'
	};

	char operationLine[256];

	if (data.mode == ObjExportPanelMode::COMPLETE) {
		snprintf(
			operationLine,
			sizeof(operationLine),
			"Static asset operation ... COMPLETE!"
		);
	}
	else if (data.mode == ObjExportPanelMode::FAILED) {
		snprintf(
			operationLine,
			sizeof(operationLine),
			"Static asset operation ... FAILED"
		);
	}
	else {
		snprintf(
			operationLine,
			sizeof(operationLine),
			"Static asset operation ...%c",
			spinnerFrames[data.spinnerFrame % 4]
		);
	}

	if (data.mode == ObjExportPanelMode::FAILED) {
		glColor4f(1.0f, 0.35f, 0.22f, 1.0f);
	}
	else {
		glColor4f(0.45f, 1.0f, 0.65f, 1.0f);
	}

	drawText2D(textX, y1 - 50, operationLine, heading);

	if (!data.statusText.empty()) {
		glColor4f(0.68f, 0.74f, 0.78f, 1.0f);
		const int statusWidth = bitmapWidth(data.statusText, smallFont);
		const bool sameLine = bitmapWidth(operationLine, heading) + 24 + statusWidth <= textWidth;
		drawText2D(sameLine ? x1 - 38 - statusWidth : textX, y1 - (sameLine ? 50 : 24),
			fitModalText(data.statusText, textWidth, smallFont).c_str(), smallFont);
	}

	glLineWidth(1.0f);
}
