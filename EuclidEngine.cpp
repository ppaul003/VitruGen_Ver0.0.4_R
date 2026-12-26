#ifdef _WIN32
#include <direct.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

#include <vector>
#include <cstdio>
#include <chrono>
#include <fstream>
#include <string>
#include <cctype>
#include <sstream>
#include <iomanip>
#include <filesystem>

#include "kernel.h"
#include "EuclidEngine.h"
#include "PngImage.h"
#include "ObjMtlImporter.h"
#include <algorithm>

using namespace std;
using namespace glm;

namespace fs = std::filesystem;

EuclidEngine* EuclidEngine::s_instance = nullptr;

namespace {
	fs::path locateVitruGenProjectRoot() {
		std::vector<fs::path> candidates;
		std::error_code error;
		candidates.push_back(fs::current_path(error));
#ifdef _WIN32
		char executablePath[MAX_PATH]{};
		const DWORD length = GetModuleFileNameA(nullptr, executablePath, MAX_PATH);
		if (length > 0 && length < MAX_PATH) {
			fs::path cursor = fs::path(executablePath).parent_path();
			for (int depth = 0; depth < 5 && !cursor.empty(); depth++) {
				candidates.push_back(cursor);
				cursor = cursor.parent_path();
			}
		}
#endif
		for (const fs::path& candidate : candidates) {
			error.clear();
			if (fs::is_directory(candidate / "INPUTS" / "TEXTURE_MAP_2D", error) &&
				fs::is_directory(candidate / "OUTPUT", error))
				return fs::weakly_canonical(candidate, error);
		}
		return fs::current_path(error);
	}
}

#ifdef _WIN32

namespace {

	HICON g_vitruGenLargeIcon = nullptr;
	HICON g_vitruGenSmallIcon = nullptr;

	bool applyVitruGenIconFromFile(
		const char* iconFilename) {

		if (!iconFilename || iconFilename[0] == '\0') {

			return false;
		}

		// Immediately after glutCreateWindow(), this should
		// resolve to the FreeGLUT window.
		HWND windowHandle = GetActiveWindow();

		// Fallback lookup using the original window title.
		if (!windowHandle) {

			windowHandle =
				FindWindowA(nullptr, "VitruGen Ver0.0.4");
		}

		if (!windowHandle) {

			printf(
				"[EuclidEngine] WARNING: "
				"Could not locate the VitruGen window.\n"
			);

			return false;
		}

		const int largeWidth = GetSystemMetrics(SM_CXICON);
		const int largeHeight = GetSystemMetrics(SM_CYICON);
		const int smallWidth = GetSystemMetrics(SM_CXSMICON);
		const int smallHeight = GetSystemMetrics(SM_CYSMICON);

		g_vitruGenLargeIcon =
			static_cast<HICON>(
				LoadImageA(
					nullptr,
					iconFilename,
					IMAGE_ICON,
					largeWidth,
					largeHeight,
					LR_LOADFROMFILE
				)
			);

		g_vitruGenSmallIcon =
			static_cast<HICON>(
				LoadImageA(
					nullptr,
					iconFilename,
					IMAGE_ICON,
					smallWidth,
					smallHeight,
					LR_LOADFROMFILE
				)
			);

		if (!g_vitruGenLargeIcon &&
			!g_vitruGenSmallIcon) {

			printf(
				"[EuclidEngine] WARNING: "
				"Could not load app icon: %s\n",
				iconFilename
			);

			return false;
		}

		if (g_vitruGenLargeIcon) {

			SendMessageA(
				windowHandle,
				WM_SETICON,
				ICON_BIG,
				reinterpret_cast<LPARAM>(g_vitruGenLargeIcon)
			);
		}

		if (g_vitruGenSmallIcon) {

			SendMessageA(
				windowHandle,
				WM_SETICON,
				ICON_SMALL,
				reinterpret_cast<LPARAM>(g_vitruGenSmallIcon)
			);
		}

		printf(
			"[EuclidEngine] Application icon loaded: %s\n",
			iconFilename
		);

		return true;
	}

	void releaseVitruGenWindowIcons() {

		if (g_vitruGenLargeIcon) {

			DestroyIcon(g_vitruGenLargeIcon);
			g_vitruGenLargeIcon = nullptr;
		}

		if (g_vitruGenSmallIcon) {

			DestroyIcon(g_vitruGenSmallIcon);
			g_vitruGenSmallIcon = nullptr;
		}
	}

} // namespace

#endif

// =============================================================================
// LIFECYCLE
// =============================================================================

EuclidEngine::EuclidEngine() {
}

EuclidEngine::~EuclidEngine() { 
	shutdown(); 
}

bool EuclidEngine::init(int argc, char** argv) {

	printf("Anaheim Systems Dynamics Inc.\n");
	printf("VitruGen Starting... \n");
	printf("Initializing generic VitruGen host architecture...\n");
	printf("Welcome to the Tesseract Generator Matrix! \n\n");

	s_instance = this;
	
	// ---------------------------------------------------------
	// 1. Create OpenGL / GLUT host.
	// ---------------------------------------------------------
	initGL(&argc, argv);
	cudaGLInit(argc, argv);

	// ---------------------------------------------------------
	// 2. Renderer MUST be created after the GL context exists.
	//
	// EuclidRenderer constructor initializes shader programs
	// and GPU resources.
	// ---------------------------------------------------------
	initRenderer();
	
	// ---------------------------------------------------------
	// 3. Wire the workspace socket.
	// ---------------------------------------------------------
	if (!initWorkspaceHost()) {

		printf(
			"[EuclidEngine] ERROR: "
			"Workspace host initialization failed.\n"
		);

		return false;
	}

	// ---------------------------------------------------------
	// 4. GLUT runtime callbacks.
	// ---------------------------------------------------------
	glutDisplayFunc(&EuclidEngine::sDisplay);
	glutReshapeFunc(&EuclidEngine::sReshape);
	glutMouseFunc(&EuclidEngine::sMouse);
	glutMotionFunc(&EuclidEngine::sMotion);
	glutPassiveMotionFunc(&EuclidEngine::sPassiveMotion);
	glutKeyboardFunc(&EuclidEngine::sKeyboard);
	glutKeyboardUpFunc(&EuclidEngine::sKeyboardUp);
	glutIdleFunc(&EuclidEngine::sIdle);
	
	glutCloseFunc(&EuclidEngine::sClose);

	return true;
}

void EuclidEngine::initGL(int* argc, char** argv) {
	glutInit(argc, argv);
	glutInitDisplayMode(GLUT_RGB | GLUT_DEPTH | GLUT_DOUBLE);
	glutInitWindowSize(kWidth, kHeight);
	glutCreateWindow("VitruGen Ver0.0.4");

#ifdef _WIN32

	applyVitruGenIconFromFile("anaheim.ico");

#endif

	// ---------------------------------------------------------
	// GLEW must initialize after the GL context exists.
	// ---------------------------------------------------------

	glewExperimental = GL_TRUE;
	const GLenum glewResult = glewInit();

	if (glewResult != GLEW_OK) {

		printf(
			"[EuclidEngine] WARNING: "
			"GLEW initialization failed: %s\n",
			glewGetErrorString(glewResult)
		);
	}

	glEnable(GL_DEPTH_TEST);
	glClearColor(0.05f, 0.05f, 0.15f, 1.0f);

	m_viewport.resize(kWidth, kHeight);
	m_viewport.applyPerspective(60.0f);

	initMenus();
}

void EuclidEngine::initRenderer() {
	if (m_renderer) return;

	m_renderer = new EuclidRenderer();

	m_renderer->setWindowSize(
		m_viewport.getWidth(),
		m_viewport.getHeight()
	);

	m_renderer->setFOV(60.0f);

	m_renderer->setWorkspaceGrid(vitru::kWorkspaceGrid);

	printf(
		"[EuclidEngine] EuclidRenderer initialized.\n"
	);
}

// --- SOCKET --- //
bool EuclidEngine::initWorkspaceHost() {
	if (!m_renderer) {

		printf(
			"[EuclidEngine] ERROR: "
			"Cannot initialize workspace host "
			"without EuclidRenderer.\n"
		);

		return false;
	}

	WorkspaceServices services;
	services.renderer = m_renderer;
	services.arbiter = &m_arbiter;
	services.viewport = &m_viewport;
	services.camera = &m_camera;
	services.assetRepository = &m_assetRepository;
	services.projectRoot = locateVitruGenProjectRoot();
	m_inputsRoot = services.projectRoot / "INPUTS";
	m_outputRoot = services.projectRoot / "OUTPUT";
	m_workspaceObj = services.projectRoot / "SINGLE_PARTICLE_DATA" / "p0.obj";

	// ---------------------------------------------------------
	// Establish host structural state.
	// ---------------------------------------------------------
	m_arbiter.setApplicationLayer(TheArbiter::ApplicationLayer::GLOBAL_SHELL);
	m_arbiter.setWorkspaceDomain(TheArbiter::WorkspaceDomain::NONE);
	m_arbiter.setActiveWorkspace(TheArbiter::WorkspaceId::DIAGNOSTIC);

	// ---------------------------------------------------------
	// Insert first cartridge.
	// ---------------------------------------------------------
	if (!m_tesseract.initialize(services)) {

		return false;
	}

	printf(
		"[EuclidEngine] Workspace services wired.\n"
	);

	return true;
}

WorkspaceFrameContext
EuclidEngine::buildWorkspaceFrameContext(float deltaTime) const {

	WorkspaceFrameContext frame;
	frame.deltaTime = deltaTime;

	frame.elapsedTime =
		static_cast<float>(glutGet(GLUT_ELAPSED_TIME)) * 0.001f;

	frame.viewportWidth = m_viewport.getWidth();
	frame.viewportHeight = m_viewport.getHeight();

	const float degreesToRadians = 0.01745329251994329577f;
	const float* rotation = m_camera.getLaggedRotation();
	frame.phiRad = rotation[0] * degreesToRadians;
	frame.thetaRad = rotation[1] * degreesToRadians;
	frame.zoom = 1.0f;
	frame.objectPreviewZs = m_camera.getObjectPreviewZs();
	frame.particleWorkspaceZs = m_camera.getParticleWorkspaceZs();
	frame.volumeRenderZs = m_camera.getVolumeRenderZs();

	frame.displayEnabled = m_displayEnabled;

	return frame;
}

void EuclidEngine::initMenus() {
	glutDetachMenu(GLUT_RIGHT_BUTTON);

	if (m_menuId != 0) {

		glutDestroyMenu(m_menuId);
		m_menuId = 0;
	}

	m_menuId =
		glutCreateMenu(&EuclidEngine::sMainMenu);
	m_workspaceMenuCommands.clear();

	glutAddMenuEntry(
		"=========================================",
		MENU_NOP
	);

	glutAddMenuEntry(
		"- VitruGen Tesseract Behavioral Object -",
		MENU_NOP
	);

	glutAddMenuEntry(
		"=========================================",
		MENU_NOP
	);

	const WorkspaceMenuPresentation workspaceMenu = m_tesseract.menu();
	for (const WorkspaceMenuItem& item : workspaceMenu.items) {
		const int slot = static_cast<int>(m_workspaceMenuCommands.size());
		m_workspaceMenuCommands.push_back(item.command);
		glutAddMenuEntry(item.label.c_str(), item.enabled
			? MENU_WORKSPACE_COMMAND_BASE + slot : MENU_NOP);
	}
	if (!workspaceMenu.items.empty())
		glutAddMenuEntry("=========================================", MENU_NOP);

	glutAddMenuEntry(
		"* Quit (esc)",
		MENU_QUIT
	);

	glutAddMenuEntry(
		"=========================================",
		MENU_NOP
	);

	if (!isAnyHostModalActive())
		glutAttachMenu(GLUT_RIGHT_BUTTON);
}


void EuclidEngine::run() { 
	if (m_exiting) return;

	glutMainLoop(); 
}

void EuclidEngine::shutdown() {
	if (m_cleaned) return;
	m_cleaned = true;

	printf(
		"[EuclidEngine] Shutting down...\n"
	);

	if (m_objExportFutureActive && m_objExportFuture.valid()) {
		m_objExportFuture.wait();
		m_objExportFutureActive = false;
	}

	if (m_staticAssetFutureActive && m_staticAssetFuture.valid()) {
		m_staticAssetFuture.wait();
		m_staticAssetFutureActive = false;
	}

	m_tesseract.shutdown();

	if (m_renderer) {
		delete m_renderer;
		m_renderer = nullptr;
	}

#ifdef _WIN32

	releaseVitruGenWindowIcons();
#endif

	s_instance = nullptr;
}

void EuclidEngine::computeFPS() {
	static int frameCount = 0;
	static int previousTime = glutGet(GLUT_ELAPSED_TIME);

	frameCount++;

	const int currentTime = glutGet(GLUT_ELAPSED_TIME);
	const int elapsed = currentTime - previousTime;

	if (elapsed < 1000)
		return;

	const float fps =
		static_cast<float>(frameCount) *
		1000.0f /
		static_cast<float>(elapsed);

	char title[128];

	snprintf(
		title,
		sizeof(title),
		"VitruGen Ver0.0.4 : %.1f fps",
		fps
	);

	glutSetWindowTitle(title);
}

void EuclidEngine::requestExit() {
	if (m_exiting) return;

	m_exiting = true;

	printf(
		"[EuclidEngine] Exit requested.\n"
	);

	glutLeaveMainLoop();
}

// =============================================================================
// CONTEXT MENU PRESENTATION / COMMAND ROUTING
// =============================================================================
void EuclidEngine::rebuildMenus() {

	initMenus();
}

// =============================================================================
// GLUT CALLBACK BRIDGE
// =============================================================================
void EuclidEngine::sDisplay() {
	if (s_instance) s_instance->onDisplay();
}

void EuclidEngine::sReshape(int w, int h) {
	if (s_instance) s_instance->onReshape(w, h);
}

void EuclidEngine::sMouse(int b, int s, int x, int y) {
	if (s_instance) s_instance->onMouse(b, s, x, y);
}

void EuclidEngine::sMotion(int x, int y) {
	if (s_instance) s_instance->onMotion(x, y);
}

void EuclidEngine::sPassiveMotion(int x, int y) {
	if (s_instance) 
		s_instance->onPassiveMotion(x, y);
}

void EuclidEngine::sMainMenu(int value) {

	if (!s_instance) return;
	if (s_instance->isAnyHostModalActive()) return;
	if (value == MENU_NOP) return;
	if (value >= MENU_WORKSPACE_COMMAND_BASE) {
		const int slot = value - MENU_WORKSPACE_COMMAND_BASE;
		if (slot >= 0 && slot < static_cast<int>(
			s_instance->m_workspaceMenuCommands.size())) {
			s_instance->m_tesseract.handleMenuCommand(
				s_instance->m_workspaceMenuCommands[slot]);
			s_instance->consumeWorkspaceHostRequest();
			s_instance->rebuildMenus();
			glutPostRedisplay();
		}
		return;
	}

	// Feed menu commands through the same raw-to-generic path
	// used by the keyboard.  Layer 0 currently exposes only the
	// host-generic ESC/Quit command.
	s_instance->onKeyboard(
		static_cast<unsigned char>(value),
		0,
		0
	);
}

void EuclidEngine::sMenuStatus(int status, int x, int y) {

	// Reserved for future generic workspace menus.
}

void EuclidEngine::sKeyboard(unsigned char k, int x, int y) {
	if (s_instance) s_instance->onKeyboard(k, x, y);
}

void EuclidEngine::sKeyboardUp(unsigned char k, int x, int y) {
	if (s_instance) s_instance->onKeyboardUp(k, x, y);
}

void EuclidEngine::sIdle() {
	if (s_instance) s_instance->onIdle();
}

void EuclidEngine::sClose() {
	if (s_instance) s_instance->onClose();
}

// =============================================================================
// RUNTIME EVENT HANDLERS
// =============================================================================
void EuclidEngine::onReshape(int w, int h) {

	m_viewport.resize(w, h);
	m_viewport.applyPerspective(60.0f);

	if (m_renderer) {
		m_renderer->setWindowSize(w, h);
		m_renderer->setFOV(60.0f);
	}

	glutPostRedisplay();
}

void EuclidEngine::onDisplay() {
	// ---------------------------------------------------------
	// Clear host framebuffer.
	// ---------------------------------------------------------
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	// ---------------------------------------------------------
	// Establish 3D projection.
	// ---------------------------------------------------------
	m_viewport.applyPerspective(60.0f);

	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity();

	// ---------------------------------------------------------
	// Update camera smoothing.
	//
	// Camera BEHAVIOR is selected by the current workspace /
	// Tesseract transition controller.
	//
	// EuclidEngine only advances and applies the camera.
	// ---------------------------------------------------------
	m_camera.updateLag();
	m_camera.updatePocketZoomLag();
	
	// ---------------------------------------------------------
	// Apply current camera pose.
	//
	// During GRID_3D transitions the Arbiter deliberately keeps
	// the structural layer unchanged until choreography ends:
	//
	// Forward:
	//     GLOBAL_SHELL remains active until camera transition
	//     finishes.
	//
	// Reverse:
	//     DOMAIN_SELECTION remains active until return animation
	//     finishes.
	//
	// The transition controller modifies the camera pose itself.
	// ---------------------------------------------------------
	if (m_arbiter.isGlobalShell()) {
		m_camera.applyMenuCameraTransform();
	}
	else {
		m_camera.applyViewCameraTransform();
	}

	const WorkspaceFrameContext frame =
		buildWorkspaceFrameContext(0.0f);

	// ---------------------------------------------------------
	// Render active cartridge.
	// ---------------------------------------------------------
	m_tesseract.render(frame);

	const WorkspacePresentation presentation =
		m_hostModalMode != HostModalMode::Hidden
		? buildHostModalPresentation()
		: m_tesseract.presentation();

	m_viewport.drawOverlay(
		presentation,
		isObjExportModalActive()
		? &m_objExportPanel
		: isStaticParticleAssetModalActive()
		? &m_staticAssetPanel : nullptr
	);

	glutSwapBuffers();
}

void EuclidEngine::onMouse(int button, int state, int x, int y) {
	if (isAnyHostModalActive()) return;
	// ---------------------------------------------------------
	// Layer 0 / domain transitions are keyboard-driven.
	//
	// Match GOLD behavior:
	//     no orbit
	//     no wheel zoom
	//     no workspace mouse interaction
	// ---------------------------------------------------------
	if (m_arbiter.isGlobalShell() || m_tesseract.workspaceInputLocked())
		return;

	const bool isWheel = button == 3 || button == 4;
	const TheArbiter::ArbiterResult result =
		m_arbiter.routeMouseButton(button, state, x, y);

	bool workspaceHandled = false;
	if (result.hasWorkspaceInput) {
		workspaceHandled = m_tesseract.handleInput(result.workspaceInput);
	}

	if (!workspaceHandled && isWheel) {
		switch (m_camera.getBehaviorMode()) {
		case CameraProcessor::CAM_SINGLE_PARTICLE_VOLUME:
		case CameraProcessor::CAM_SINGLE_PARTICLE_MARCHING_CUBES:
			m_camera.zoomVolumeRenderByWheel(button);
			break;
		case CameraProcessor::CAM_SINGLE_PARTICLE_ORBIT_CLOSE:
		case CameraProcessor::CAM_SINGLE_PARTICLE_WORKPLANE_LOCKED:
			m_camera.zoomParticleWorkspaceByWheel(button);
			break;
		case CameraProcessor::CAM_STANDARD_OBJECT_ORBIT:
		case CameraProcessor::CAM_STANDARD_OBJECT_SELECTION_LOCKED:
			m_camera.zoomObjectPreviewByWheel(button);
			break;
		default:
			m_camera.zoomByWheel(button);
			break;
		}
		workspaceHandled = true;
	}

	if (!workspaceHandled) {
		workspaceHandled = m_mouse.onButton(
			button, state, x, y, m_camera.getTranslation());
	}

	if (workspaceHandled || result.requestRedraw) {

		glutPostRedisplay();
	}
}

void EuclidEngine::onMotion(int x, int y) {

	if (isAnyHostModalActive())
		return;

	const TheArbiter::ArbiterResult result =
		m_arbiter.routePointerMove(x, y);

	bool workspaceHandled = false;
	if (result.hasWorkspaceInput) {
		workspaceHandled = m_tesseract.handleInput(result.workspaceInput);
	}

	if (!workspaceHandled && m_camera.orbitEnabled()) {
		m_mouse.onMotion(
			x,
			y,
			m_camera.getRotation(),
			m_camera.getOrbitSensitivityScale());
	}

	glutPostRedisplay();
}

void EuclidEngine::onPassiveMotion(int x, int y) {
	if (isAnyHostModalActive()) return;
	if (m_arbiter.isGlobalShell() ||
		m_tesseract.workspaceInputLocked()) return;

	const TheArbiter::ArbiterResult result =
		m_arbiter.routePointerMove(x, y);

	if (result.hasWorkspaceInput) {

		m_tesseract.handleInput(result.workspaceInput);
	}

	m_mouse.onPassiveMotion(x, y);
}

void EuclidEngine::onKeyboard(unsigned char key, int x, int y) {

	const KeyboardInput::KeyEvent event =
		m_keyboard.onKey(key, x, y);
	// One physical E/Enter or Q press advances at most one editor stage.
	if (event.signal == KeyboardInput::KEY_E || event.signal == KeyboardInput::KEY_ENTER ||
		event.signal == KeyboardInput::KEY_Q) {
		if (event.signal == m_heldShellCommand) return;
		if (m_arbiter.isGlobalShell() || m_tesseract.referenceControlsActive())
			m_heldShellCommand = event.signal;
	}
	const bool adjustmentKey =
		event.signal == KeyboardInput::KEY_A ||
		event.signal == KeyboardInput::KEY_D ||
		((m_tesseract.illuminationEditing() || m_tesseract.referenceControlsActive()) &&
			(event.signal == KeyboardInput::KEY_W || event.signal == KeyboardInput::KEY_S));

	// FreeGLUT may also deliver platform-generated key-down repeats. Once a
	// controlled hold is active, suppress those duplicates so repeat speed is
	// deterministic and the initial key press is applied exactly once.
	if (adjustmentKey && event.signal == m_heldAdjustmentSignal)
		return;

	if (!adjustmentKey || m_heldAdjustmentSignal != KeyboardInput::KEY_NONE)
		clearHeldAdjustmentInput();

	// GOLD modal priority: OBJ, then named asset persistence,
	// then any remaining generic host workflow.
	if (handleObjExportModalKeyboard(event)) {
		glutPostRedisplay();
		return;
	}

	// ---------------------------------------------------------
	// GOLD static asset modal has absolute input priority.
	// ---------------------------------------------------------
	if (handleStaticParticleAssetModalKeyboard(event)) {
		glutPostRedisplay();
		return;
	}

	// Existing generic modal remains available for workflows
	// we haven't migrated yet.
	if (handleHostModalKeyboard(key)) {
		glutPostRedisplay();
		return;
	}

	const TheArbiter::ArbiterResult result =
		m_arbiter.routeKeyboard(event);

	// ---------------------------------------------------------
	// Host command.
	// ---------------------------------------------------------
	if (result.arbiterCommand == TheArbiter::ArbiterCommand::CMD_EXIT) {

		requestExit();
		return;
	}

	// ---------------------------------------------------------
	// Workspace command.
	// ---------------------------------------------------------
	bool workspaceHandled = false;
	if (result.hasWorkspaceInput) {
		workspaceHandled = m_tesseract.handleInput(result.workspaceInput);
		if (workspaceHandled) {
			consumeWorkspaceHostRequest();
			rebuildMenus();
			glutPostRedisplay();
		}
	}

	if (adjustmentKey) {
		m_heldAdjustmentSignal = event.signal;
		m_heldAdjustmentRawKey = key;
		m_heldAdjustmentX = x;
		m_heldAdjustmentY = y;
		m_nextHeldAdjustmentRepeatMs = 0;
		if (workspaceHandled &&
			m_tesseract.allowsInputRepeat(result.workspaceInput)) {
			m_nextHeldAdjustmentRepeatMs =
				glutGet(GLUT_ELAPSED_TIME) +
				kHeldAdjustmentInitialDelayMs;
		}
	}

	if (result.requestRedraw) {

		glutPostRedisplay();
	}

	if (result.rebuildMenu) {

		rebuildMenus();
	}
}

void EuclidEngine::onKeyboardUp(unsigned char key, int x, int y) {
	(void)x;
	(void)y;
	const KeyboardInput::KeyEvent event =
		m_keyboard.onKey(key, 0, 0);
	if (event.signal == m_heldShellCommand)
		m_heldShellCommand = KeyboardInput::KEY_NONE;
	if (event.signal == m_heldAdjustmentSignal)
		clearHeldAdjustmentInput();
}

void EuclidEngine::clearHeldAdjustmentInput() {
	m_heldAdjustmentSignal = KeyboardInput::KEY_NONE;
	m_heldAdjustmentRawKey = 0;
	m_heldAdjustmentX = 0;
	m_heldAdjustmentY = 0;
	m_nextHeldAdjustmentRepeatMs = 0;
}

void EuclidEngine::advanceHeldAdjustmentInput(int currentTimeMs) {
	if (m_heldAdjustmentSignal == KeyboardInput::KEY_NONE ||
		m_nextHeldAdjustmentRepeatMs <= 0 ||
		currentTimeMs < m_nextHeldAdjustmentRepeatMs)
		return;

	if (isAnyHostModalActive() || m_tesseract.workspaceInputLocked()) {
		clearHeldAdjustmentInput();
		return;
	}

	const KeyboardInput::KeyEvent event = m_keyboard.onKey(
		m_heldAdjustmentRawKey,
		m_heldAdjustmentX,
		m_heldAdjustmentY);
	const TheArbiter::ArbiterResult result =
		m_arbiter.routeKeyboard(event);

	if (!result.hasWorkspaceInput ||
		!m_tesseract.allowsInputRepeat(result.workspaceInput) ||
		!m_tesseract.handleInput(result.workspaceInput)) {
		clearHeldAdjustmentInput();
		return;
	}

	consumeWorkspaceHostRequest();
	glutPostRedisplay();
	m_nextHeldAdjustmentRepeatMs =
		currentTimeMs + kHeldAdjustmentRepeatIntervalMs;
}

void EuclidEngine::onIdle() {
	
	static int previousTimeMs =
		glutGet(GLUT_ELAPSED_TIME);

	const int currentTimeMs =
		glutGet(GLUT_ELAPSED_TIME);

	const int elapsedMs = currentTimeMs - previousTimeMs;
	previousTimeMs = currentTimeMs;

	float deltaTime =
		static_cast<float>(elapsedMs) * 0.001f;

	// ---------------------------------------------------------
	// Prevent giant animation jumps after breakpoints,
	// window stalls, etc.
	// ---------------------------------------------------------
	deltaTime = (std::min)(deltaTime, 0.050f);
	advanceHeldAdjustmentInput(currentTimeMs);

	// ---------------------------------------------------------
	// Advance host-side asynchronous persistence jobs.
	//
	// StaticParticleAssetIO performs filesystem / CPU loading
	// in its worker thread. Completion is consumed here on the
	// GLUT/main thread so renderer/CUDA resources can safely be
	// updated.
	// ---------------------------------------------------------
	advanceStaticParticleAssetJob();
	advanceObjExportJob();

	const WorkspaceFrameContext frame =
		buildWorkspaceFrameContext(deltaTime);

	m_tesseract.update(frame);
	consumeWorkspaceHostRequest();

	computeFPS();
	glutPostRedisplay();
}

void EuclidEngine::onClose() {

	shutdown();
}

void EuclidEngine::openStaticParticleLoadPanel(StaticAssetJobKind kind) {
	if (isAnyHostModalActive() ||
		m_staticAssetFutureActive) return;

	if (kind == StaticAssetJobKind::SubLinkMesh) {
		// Direct OBJ picker: include standalone models and exported static-particle geometry.
		// Never offer the transient SINGLE_PARTICLE_DATA/p0.obj as an attachment.
		m_staticAssetCatalog.clear();
		const auto scan = [&](const fs::path& root, const char* source) {
			std::error_code ec;
			fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
			for (; !ec && it != end; it.increment(ec)) {
				std::error_code fileError;
				if (!it->is_regular_file(fileError)) continue;
				std::string ext = it->path().extension().string();
				std::transform(ext.begin(), ext.end(), ext.begin(),
					[](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
				if (ext != ".obj") continue;
				vitru::StaticAssetCatalogEntry entry;
				entry.displayName = it->path().stem().string();
				entry.source = source;
				entry.manifestPath = it->path(); // source path for this detached OBJ job
				entry.valid = true;
				entry.validationMessage = "OBJ";
				m_staticAssetCatalog.push_back(std::move(entry));
			}
		};
		scan(m_inputsRoot, "INPUT");
		scan(m_outputRoot, "OUTPUT");
		std::sort(m_staticAssetCatalog.begin(), m_staticAssetCatalog.end(),
			[](const auto& a, const auto& b) {
				return a.displayName == b.displayName ? a.manifestPath < b.manifestPath : a.displayName < b.displayName;
			});
	}
	else {
		m_staticAssetCatalog =
			vitru::enumerateStaticParticleAssets(m_inputsRoot, m_outputRoot / "STATIC_PARTICLES");
	}

	vector<vitru::StaticAssetCatalogEntry> valid;

	for (const auto& entry : m_staticAssetCatalog) {
		if (entry.valid) valid.push_back(entry);
	}

	m_staticAssetCatalog.swap(valid);
	m_staticAssetPanel = ViewPort::ObjExportPanelData{};
	m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::SELECT;

	const bool reference = kind == StaticAssetJobKind::Reference;
	m_staticAssetPanel.titleText = kind == StaticAssetJobKind::SubLinkMesh
		? "VITRUGEN SUB-LINK OBJ LOAD" :
		reference ? "VITRUGEN REFERENCE MODEL LOAD" : "VITRUGEN STATIC PARTICLE LOAD";

	m_staticAssetPanel.selectedIndex = 0;

	// Only shorten paths for display. Loading still uses the original catalog entry.
	const auto projectRoot = m_inputsRoot.parent_path();
	for (const auto& entry : m_staticAssetCatalog) {
		if (reference && entry.manifestPath == m_lastReferenceManifest)
			m_staticAssetPanel.selectedIndex = static_cast<int>(m_staticAssetPanel.assets.size());
		const auto relative = entry.manifestPath.lexically_relative(projectRoot);
		m_staticAssetPanel.assets.push_back({
			entry.displayName, entry.source, entry.validationMessage,
			(relative.empty() ? entry.manifestPath : relative).generic_string()
		});
	}

	m_staticAssetJobKind = kind;
	glutDetachMenu(GLUT_RIGHT_BUTTON);

	glutPostRedisplay();
}

void EuclidEngine::openStaticParticleSaveAsPanel() {
	if (isAnyHostModalActive() || m_staticAssetFutureActive) return;

	m_hostTextEntry.beginAssetName(
		"STATIC PARTICLE ASSET NAME", "", 64);
	m_staticAssetPanel = ViewPort::ObjExportPanelData{};
	m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::NAME_ENTRY;
	m_staticAssetPanel.titleText = "VITRUGEN STATIC PARTICLE SAVE AS";
	m_staticAssetPanel.promptText = m_hostTextEntry.getPrompt();
	m_staticAssetPanel.inputText = m_hostTextEntry.getBuffer();
	m_staticAssetPanel.statusText = m_hostTextEntry.getStatusMessage();
	m_staticAssetJobKind = StaticAssetJobKind::Save;
	glutDetachMenu(GLUT_RIGHT_BUTTON);
	glutPostRedisplay();
}

void EuclidEngine::openStaticParticleSaveConfirm(
	const std::string& displayName) {
	if (isObjExportModalActive() || m_staticAssetFutureActive) return;
	vitru::StaticParticleAsset asset;
	if (!makeCurrentStaticParticleAsset(asset)) {
		m_staticAssetPanel = ViewPort::ObjExportPanelData{};
		m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
		m_staticAssetPanel.titleText = "VITRUGEN STATIC PARTICLE SAVE";
		m_staticAssetPanel.statusText = "No canonical mesh or active asset.";
		m_staticAssetPanel.logLines.push_back("SAVE disabled: no valid StaticParticleAsset is active.");
		return;
	}
	if (displayName.empty()) {
		const vitru::StaticParticleAsset* active =
			m_assetRepository.activeStaticParticle();
		if (!active || active->name.empty()) {
			m_staticAssetPanel = ViewPort::ObjExportPanelData{};
			m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
			m_staticAssetPanel.titleText = "VITRUGEN STATIC PARTICLE SAVE";
			m_staticAssetPanel.statusText = "Use SAVE STATIC PARTICLE AS first.";
			m_staticAssetPanel.logLines.push_back("SAVE disabled: active asset has no named output location.");
			return;
		}
		m_pendingStaticAssetName = active->name;
	}
	else {
		m_pendingStaticAssetName = displayName;
	}
	m_staticAssetPanel = ViewPort::ObjExportPanelData{};
	m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::CONFIRM;
	m_staticAssetPanel.titleText = "VITRUGEN STATIC PARTICLE SAVE";
	m_staticAssetPanel.confirmText = "Save named asset: " + m_pendingStaticAssetName + " ?";
	m_staticAssetPanel.yesSelected = true;
	m_staticAssetJobKind = StaticAssetJobKind::Save;
	glutDetachMenu(GLUT_RIGHT_BUTTON);
	glutPostRedisplay();
}

void EuclidEngine::beginStaticParticleAssetJob() {
	if (m_staticAssetFutureActive) return;
	StaticAssetJobKind kind = m_staticAssetJobKind;
	vitru::StaticParticleAsset source;
	fs::path manifest;
	if (kind == StaticAssetJobKind::Save) {
		if (!makeCurrentStaticParticleAsset(source)) {
			m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
			m_staticAssetPanel.statusText = "Active asset validation failed.";
			return;
		}
	}
	else if (kind == StaticAssetJobKind::Load || kind == StaticAssetJobKind::Reference ||
		kind == StaticAssetJobKind::SubLinkMesh) {
		if (m_staticAssetCatalog.empty() || m_staticAssetPanel.selectedIndex < 0 ||
			m_staticAssetPanel.selectedIndex >= static_cast<int>(m_staticAssetCatalog.size())) return;
		manifest = m_staticAssetCatalog[static_cast<size_t>(m_staticAssetPanel.selectedIndex)].manifestPath;
	}
	else return;

	m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::WORKING;
	m_staticAssetPanel.progressPercent = 10;
	m_staticAssetPanel.spinnerFrame = 0;
	m_staticAssetPanel.statusText = kind == StaticAssetJobKind::Save
		? "validating mesh" : kind == StaticAssetJobKind::SubLinkMesh ? "reading OBJ/MTL" : "reading VSPA";
	m_staticAssetPanel.logLines.clear();
	m_staticAssetPanel.logLines.push_back(kind == StaticAssetJobKind::Save
		? "[VSPA] validating mesh and material resources"
		: kind == StaticAssetJobKind::SubLinkMesh ? "[OBJ] reading selected attachment" : "[VSPA] reading selected manifest");
	const fs::path outputRoot = m_outputRoot;
	const fs::path workspace = m_workspaceObj;
	const std::string name = m_pendingStaticAssetName;
	m_staticAssetFuture = std::async(std::launch::async,
		[kind, source, manifest, outputRoot, workspace, name]() mutable {
			StaticAssetAsyncResult result;
			if (kind == StaticAssetJobKind::Save) {
				result.success = vitru::saveStaticParticleBundle(
					source, outputRoot, name, workspace, result.report);
				if (result.success) {
					vitru::StaticAssetOperationReport reopened;
					result.success = vitru::loadStaticParticleBundle(
						result.report.manifestPath, result.asset, reopened,
						nullptr, workspace);
					result.report.warnings.insert(result.report.warnings.end(),
						reopened.warnings.begin(), reopened.warnings.end());
					result.report.errors.insert(result.report.errors.end(),
						reopened.errors.begin(), reopened.errors.end());
				}
			}
			else if (kind == StaticAssetJobKind::Reference) {
				result.success = vitru::readStaticParticleSource(manifest, result.asset, result.report);
			}
			else if (kind == StaticAssetJobKind::SubLinkMesh) {
				// VitruGen bundles organize OBJ, MTL and textures under sibling folders.
				fs::path root = manifest.parent_path();
				if (root.filename() == "geometry") root = root.parent_path();
				vitru::ObjImportReport imported;
				result.report.phase = "loading OBJ/MTL";
				result.success = vitru::importObjStaticParticle(manifest, root, result.asset, imported);
				result.report.warnings = std::move(imported.warnings);
				result.report.errors = std::move(imported.errors);
				if (result.success) {
					// OBJ import resolves MTL paths; decode PNGs on the same CPU worker.
					for (auto& texture : result.asset.textures) {
						if (texture.type != vitru::TextureType::Texture2D || !texture.valid) continue;
						vitru::ImageRGBA8 image;
						std::string error;
						if (!vitru::loadPngImage(texture.sourcePath, image, &error, true)) {
							texture.valid = false;
							texture.loaded = false;
							result.report.warnings.push_back("Texture fallback active: " + error);
							continue;
						}
						texture.width = image.width;
						texture.height = image.height;
						texture.channels = 4u;
						texture.pixels = std::move(image.pixels);
						texture.loaded = true;
					}
					result.asset.refreshDerivedData();
					result.success = result.asset.validate(&result.report.errors);
				}
			}
			else {
				result.success = vitru::loadStaticParticleBundle(
					manifest, result.asset, result.report, nullptr, workspace);
			}
			return result;
		});
	m_staticAssetFutureActive = true;
	m_staticAssetLastSpinnerMs = glutGet(GLUT_ELAPSED_TIME);
}

void EuclidEngine::advanceStaticParticleAssetJob() {
	if (!m_staticAssetFutureActive || 
		!m_staticAssetFuture.valid()) return;

	const int now = glutGet(GLUT_ELAPSED_TIME);

	// ---------------------------------------------------------
	// GOLD-style visible progress / spinner.
	// ---------------------------------------------------------
	if (now - m_staticAssetLastSpinnerMs >= 100) {

		m_staticAssetPanel.spinnerFrame =
			(m_staticAssetPanel.spinnerFrame + 1) % 4;

		m_staticAssetPanel.progressPercent =
			(std::min)(90, m_staticAssetPanel.progressPercent + 1);

		m_staticAssetLastSpinnerMs = now;
	}

	// ---------------------------------------------------------
	// Filesystem / CPU asset load still running.
	// ---------------------------------------------------------
	if (m_staticAssetFuture.wait_for(chrono::milliseconds(0)) !=
		future_status::ready) return;

	// ---------------------------------------------------------
	// Worker completed.
	// ---------------------------------------------------------
	StaticAssetAsyncResult result;
	m_staticAssetFutureActive = false;
	try {
		result = m_staticAssetFuture.get();
	}
	catch (const std::exception& error) {
		m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
		m_staticAssetPanel.statusText = "Asset operation failed";
		m_staticAssetPanel.logLines.push_back(error.what());
		return;
	}

	for (const string& warning : result.report.warnings)
		m_staticAssetPanel.logLines.push_back("[WARN] " + warning);

	for (const string& error : result.report.errors)
		m_staticAssetPanel.logLines.push_back("[ERROR] " + error);

	if (!result.success) {
		m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
		m_staticAssetPanel.statusText = result.report.phase;
		return;
	}

	// Reference uploads run on the GL thread. Never fall through to installing
	// the active particle, restoring its volume or refreshing the workspace OBJ.
	if (m_staticAssetJobKind == StaticAssetJobKind::SubLinkMesh) {
		if (!m_tesseract.finishSubLinkMeshPick(result.asset)) {
			m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
			m_staticAssetPanel.statusText = "Attachment mesh unavailable";
			m_staticAssetPanel.logLines.push_back("[ERROR] Cannot display this OBJ. Q: Return to list");
			return;
		}
		closeStaticParticleAssetPanel();
		return;
	}
	if (m_staticAssetJobKind == StaticAssetJobKind::Reference) {
		if (!m_tesseract.finishReferencePick(&result.asset)) {
			m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
			m_staticAssetPanel.statusText = "Reference mesh unavailable";
			m_staticAssetPanel.logLines.push_back("[ERROR] Cannot display this mesh. Q: Return to list");
			return;
		}
		m_lastReferenceManifest = result.report.manifestPath;
		closeStaticParticleAssetPanel();
		return;
	}

	// =========================================================
	// INSTALL CANONICAL ASSET
	// =========================================================
	const vitru::AssetId id = m_assetRepository.addStaticParticle(result.asset);
	m_assetRepository.setActiveStaticParticle(id);

	vitru::StaticParticleAsset* active =
		m_assetRepository.activeStaticParticle();

	if (!active) {
		
		m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
		m_staticAssetPanel.statusText = "Active asset repository commit failed.";

		return;
	}
	
	// =========================================================
	// GPU MESH / MATERIAL / TEXTURE UPLOAD
	//
	// MUST happen on GLUT / GL main thread.
	// =========================================================
	if (!m_renderer || !m_renderer->loadParticleStaticAsset(*active)) {

		m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
		m_staticAssetPanel.statusText = "GPU asset upload failed.";

		m_staticAssetPanel.logLines.push_back(
			"[ERROR] renderer could not "
			"upload the loaded asset"
		);

		return;
	}

	// ---------------------------------------------------------
	// Restore the optional native scalar field on the main thread.
	//
	// Bundle parsing and binary file reading happened in the async
	// worker. CUDA upload happens here, where the application CUDA/GL
	// context is active.
	// ---------------------------------------------------------
	bool editableVolumeRestored = false;

	if (active->volumetricSource.available) {

		const int3 sourceDimensions =
			make_int3(
				static_cast<int>(active->volumetricSource.dimensions[0]),
				static_cast<int>(active->volumetricSource.dimensions[1]),
				static_cast<int>(active->volumetricSource.dimensions[2])
			);

		if (!m_tesseract.restoreSingleParticleVolume(active->volumetricSource.samples, sourceDimensions)) {
			
			m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
			m_staticAssetPanel.statusText = "Native FLOAT32_SDF GPU restore failed.";

			m_staticAssetPanel.logLines.push_back(
				"[ERROR] native volume "
				"could not be restored"
			);
			
			return;
		}

		editableVolumeRestored = true;

		m_staticAssetPanel.logLines.push_back(
			"[VSPA] native FLOAT32_SDF "
			"volume restored"
		);
	}

	// =========================================================
	// ACTIVATE LOADED SINGLE_PARTICLE
	//
	// This is the reconstructed equivalent of GOLD's
	// applySingleParticleConfigToSystem() path.
	//
	// It switches the cartridge to:
	//
	//     LoadedStaticMesh
	//     ParticleRenderMode::Mesh
	//
	// without returning workspace semantics to EuclidEngine.
	// =========================================================
	const bool previewSave = m_staticAssetJobKind == StaticAssetJobKind::Save &&
		m_tesseract.singleParticleSubLinkPreviewActive();
	if (previewSave) {
		m_tesseract.finishSingleParticleSubLinkPreviewSave(*active, editableVolumeRestored);
	}
	else {
		m_tesseract.activateLoadedSingleParticleBase(editableVolumeRestored);
	}
	if (!previewSave && !m_tesseract.restoreSingleParticleSubLinks(*active)) {
		m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
		m_staticAssetPanel.statusText = "Sub-link GPU restore failed.";
		m_staticAssetPanel.logLines.push_back("[ERROR] Assembly attachment restoration failed.");
		return;
	}

	// =========================================================
	// COMPLETE
	// =========================================================
	m_staticAssetPanel.mode = ViewPort::ObjExportPanelMode::COMPLETE;
	m_staticAssetPanel.progressPercent = 100;

	m_staticAssetPanel.statusText =
		editableVolumeRestored
		? "geometry, materials, textures, p0 and native volume ready"
		: "geometry, materials, textures and p0 ready";

	m_staticAssetPanel.logLines.push_back("[VSPA] active repository and p0.obj refreshed");
	m_staticAssetPanel.logLines.push_back("[EuclidRenderer] textured material ranges uploaded");
	
	rebuildMenus();
	glutPostRedisplay();
}

void EuclidEngine::closeStaticParticleAssetPanel() {
	if (m_staticAssetFutureActive) return;
	if (m_staticAssetJobKind == StaticAssetJobKind::Reference &&
		m_staticAssetPanel.mode == ViewPort::ObjExportPanelMode::SELECT)
		m_tesseract.finishReferencePick(nullptr);
	m_staticAssetPanel = ViewPort::ObjExportPanelData{};
	m_staticAssetCatalog.clear();
	m_staticAssetJobKind = StaticAssetJobKind::None;
	m_pendingStaticAssetName.clear();
	m_hostTextEntry.reset();
	rebuildMenus();
	glutPostRedisplay();
}

bool EuclidEngine::handleStaticParticleAssetModalKeyboard(const KeyboardInput::KeyEvent& event) {

	if (!isStaticParticleAssetModalActive()) return false;
	using Mode = ViewPort::ObjExportPanelMode;

	if (m_staticAssetPanel.mode == Mode::NAME_ENTRY) {
		const TextEntryAction action =
			m_hostTextEntry.handleRawKey(event.rawKey);
		m_staticAssetPanel.inputText = m_hostTextEntry.getBuffer();
		m_staticAssetPanel.statusText = m_hostTextEntry.getStatusMessage();
		if (action == TextEntryAction::Committed) {
			const std::string name = m_hostTextEntry.getNormalizedText();
			m_hostTextEntry.reset();
			openStaticParticleSaveConfirm(name);
		}
		else if (action == TextEntryAction::Cancelled) {
			closeStaticParticleAssetPanel();
		}
		glutPostRedisplay();
		return true;
	}

	// --- SELECT --- //
	if (m_staticAssetPanel.mode == Mode::SELECT) {

		if (event.signal == KeyboardInput::KEY_W && !m_staticAssetCatalog.empty())
			m_staticAssetPanel.selectedIndex = (m_staticAssetPanel.selectedIndex - 1 + static_cast<int>(m_staticAssetCatalog.size())) % static_cast<int>(m_staticAssetCatalog.size());
		else if (event.signal == KeyboardInput::KEY_S && !m_staticAssetCatalog.empty())
			m_staticAssetPanel.selectedIndex = (m_staticAssetPanel.selectedIndex + 1) % static_cast<int>(m_staticAssetCatalog.size());
		else if ((event.signal == KeyboardInput::KEY_E || event.signal == KeyboardInput::KEY_ENTER) && !m_staticAssetCatalog.empty()) beginStaticParticleAssetJob();
		else if (event.signal == KeyboardInput::KEY_Q || event.signal == KeyboardInput::KEY_ESCAPE) closeStaticParticleAssetPanel();
		glutPostRedisplay(); return true;
	}

	// --- CONFIRM --- //
	if (m_staticAssetPanel.mode == Mode::CONFIRM) {
		if (event.signal == KeyboardInput::KEY_W || event.signal == KeyboardInput::KEY_S || event.signal == KeyboardInput::KEY_A || event.signal == KeyboardInput::KEY_D) m_staticAssetPanel.yesSelected = !m_staticAssetPanel.yesSelected;
		else if (event.signal == KeyboardInput::KEY_E || event.signal == KeyboardInput::KEY_ENTER) { if (m_staticAssetPanel.yesSelected) beginStaticParticleAssetJob(); else closeStaticParticleAssetPanel(); }
		else if (event.signal == KeyboardInput::KEY_Q || event.signal == KeyboardInput::KEY_ESCAPE) closeStaticParticleAssetPanel();
		glutPostRedisplay(); return true;
	}

	// --- WORKING --- //
	if (m_staticAssetPanel.mode == Mode::WORKING) return true;

	// A failed reference can be reselected without losing the current comparison.
	if ((m_staticAssetJobKind == StaticAssetJobKind::Reference || m_staticAssetJobKind == StaticAssetJobKind::SubLinkMesh) &&
		m_staticAssetPanel.mode == Mode::FAILED) {
		if (event.signal == KeyboardInput::KEY_E || event.signal == KeyboardInput::KEY_ENTER ||
			event.signal == KeyboardInput::KEY_Q || event.signal == KeyboardInput::KEY_ESCAPE) {
			m_staticAssetPanel.mode = Mode::SELECT;
			glutPostRedisplay();
		}
		return true;
	}

	// --- FAILED --- //
	if (event.signal == KeyboardInput::KEY_E || event.signal == KeyboardInput::KEY_ENTER || event.signal == KeyboardInput::KEY_Q || event.signal == KeyboardInput::KEY_ESCAPE) closeStaticParticleAssetPanel();
	
	return true;
}

bool EuclidEngine::isStaticParticleAssetModalActive() const {
	return m_staticAssetPanel.mode != ViewPort::ObjExportPanelMode::HIDDEN;
}

void EuclidEngine::refreshTextureMap2DOutputCatalog() {
	std::vector<vitru::StaticAssetCatalogEntry> catalog =
		vitru::enumerateStaticParticleAssets(
			m_inputsRoot,
			m_outputRoot / "STATIC_PARTICLES");

	catalog.erase(
		std::remove_if(
			catalog.begin(), catalog.end(),
			[](const vitru::StaticAssetCatalogEntry& entry) {
				return entry.source != "OUTPUT";
			}),
		catalog.end());

	m_tesseract.replaceTextureMap2DOutputCatalog(std::move(catalog));
}

void EuclidEngine::refreshTextureMap2DBaseMaterialCatalog() {
	const fs::path root =
		m_inputsRoot / "TEXTURE_MAP_2D" / "BASE_MATERIALS";
	std::error_code error;
	std::vector<vitru::BaseMaterialCatalogEntry> catalog;
	if (fs::is_directory(root, error) && !error) {
		fs::recursive_directory_iterator iterator(
			root, fs::directory_options::skip_permission_denied, error);
		const fs::recursive_directory_iterator end;
		while (!error && iterator != end) {
			const fs::directory_entry entry = *iterator;
			std::error_code entryError;
			std::string extension = entry.path().extension().string();
			std::transform(extension.begin(), extension.end(),
				extension.begin(), [](unsigned char c) {
					return static_cast<char>(std::tolower(c));
				});
			if (entry.is_regular_file(entryError) && !entryError &&
				extension == ".png") {
				vitru::BaseMaterialCatalogEntry item;
				item.id = entry.path().lexically_normal().generic_string();
				item.displayName = entry.path().stem().string();
				item.rootPath = entry.path().parent_path();
				item.baseColorPath = entry.path();
				vitru::ImageRGBA8 image;
				std::string imageError;
				item.valid = vitru::loadPngImage(
					entry.path(), image, &imageError, true);
				item.status = item.valid ? "READY" : imageError;
				if (item.valid) {
					item.width = image.width;
					item.height = image.height;
				}
				catalog.push_back(std::move(item));
			}
			iterator.increment(error);
		}
	}
	std::sort(catalog.begin(), catalog.end(),
		[](const vitru::BaseMaterialCatalogEntry& a,
			const vitru::BaseMaterialCatalogEntry& b) {
			return a.displayName < b.displayName;
		});
	m_tesseract.replaceTextureMap2DBaseMaterialCatalog(
		std::move(catalog));
}

void EuclidEngine::beginTextureMap2DTextEntry(
	TextureMapTextPurpose purpose,
	const std::string& suggestedName) {
	if (isAnyHostModalActive()) return;
	m_textureMapTextPurpose = purpose;
	const char* prompt =
		purpose == TextureMapTextPurpose::AssetSaveAs
		? "STATIC PARTICLE ASSET NAME"
		: "SURFACE TARGET NAME";
	m_hostTextEntry.beginAssetName(prompt, suggestedName, 64);
	m_hostModalMode = HostModalMode::SaveName;
	m_hostModalMessage.clear();
	glutDetachMenu(GLUT_RIGHT_BUTTON);
}

bool EuclidEngine::saveTextureMap2DCurrent() {
	TextureMap2DWorkspace* workspace =
		m_tesseract.textureMap2DWorkspace();
	if (!workspace || workspace->session().dirty) return false;
	const vitru::StaticParticleAsset* asset =
		m_assetRepository.findStaticParticle(
			workspace->target().assetId);
	if (!asset || asset->name.empty()) return false;
	vitru::StaticAssetOperationReport report;
	const bool saved = vitru::saveStaticParticleBundle(
		*asset, m_outputRoot, asset->name, m_workspaceObj, report);
	workspace->completeSaveRequest(
		saved, vitru::INVALID_ASSET_ID,
		saved ? "SAVE CURRENT SP_ASSET: SUCCESS"
			: "SAVE CURRENT SP_ASSET: FAILED");
	if (saved) refreshTextureMap2DOutputCatalog();
	return saved;
}

bool EuclidEngine::saveTextureMap2DAs(
	const std::string& assetName) {
	TextureMap2DWorkspace* workspace =
		m_tesseract.textureMap2DWorkspace();
	if (!workspace) return false;
	vitru::StaticParticleAsset snapshot;
	std::string diagnostic;
	if (!workspace->buildSaveAsSnapshot(
		assetName, snapshot, &diagnostic,
		m_textureMapSaveAsSurfaceTargetName)) {
		workspace->completeSaveRequest(
			false, vitru::INVALID_ASSET_ID, diagnostic);
		return false;
	}
	vitru::StaticAssetOperationReport report;
	if (!vitru::saveStaticParticleBundle(
		snapshot, m_outputRoot, assetName,
		m_workspaceObj, report)) {
		workspace->completeSaveRequest(
			false, vitru::INVALID_ASSET_ID,
			"SAVE STATIC PARTICLE AS: FAILED");
		return false;
	}
	vitru::StaticParticleAsset reopened;
	vitru::StaticAssetOperationReport loadReport;
	if (!vitru::loadStaticParticleBundle(
		report.manifestPath, reopened, loadReport,
		nullptr, m_workspaceObj)) {
		workspace->completeSaveRequest(
			false, vitru::INVALID_ASSET_ID,
			"SAVE AS RELOAD FAILED");
		return false;
	}
	const vitru::AssetId id =
		m_assetRepository.addStaticParticle(std::move(reopened));
	m_assetRepository.setActiveStaticParticle(id);
	const vitru::StaticParticleAsset* saved =
		m_assetRepository.findStaticParticle(id);
	if (m_renderer && saved)
		m_renderer->loadParticleStaticAsset(*saved);
	workspace->completeSaveRequest(
		true, id,
		"SAVE STATIC PARTICLE AS: SUCCESS");
	refreshTextureMap2DOutputCatalog();
	m_textureMapSaveAsSurfaceTargetName.clear();
	return true;
}

void EuclidEngine::consumeWorkspaceHostRequest() {
	using GridRequest = TextureMap2DWorkspace::HostRequestType;
	const TextureMap2DWorkspace::HostRequest gridRequest =
		m_tesseract.takeTextureMap2DHostRequest();

	if (gridRequest.type == GridRequest::RefreshOutputCatalog) {
		refreshTextureMap2DOutputCatalog();
	}
	else if (gridRequest.type == GridRequest::LoadTarget) {
		const std::string targetName = gridRequest.target.displayName;
		vitru::StaticParticleAsset loadedAsset;
		vitru::StaticAssetOperationReport report;

		if (!gridRequest.target.valid ||
			!vitru::loadStaticParticleBundle(
				gridRequest.target.manifestPath,
				loadedAsset,
				report,
				nullptr,
				{})) {
			m_tesseract.completeTextureMap2DTargetLoad(
				false,
				false,
				vitru::INVALID_ASSET_ID,
				targetName,
				"TARGET LOAD FAILED: " + targetName +
				" | CONFIGURATION LOCKED.");
		}
		else {
			vitru::AssetId assetId = vitru::INVALID_ASSET_ID;
			if (gridRequest.replaceAssetId != vitru::INVALID_ASSET_ID &&
				m_assetRepository.findStaticParticle(gridRequest.replaceAssetId)) {
				assetId = gridRequest.replaceAssetId;
				if (!m_assetRepository.replaceStaticParticle(
					assetId, std::move(loadedAsset))) {
					assetId = vitru::INVALID_ASSET_ID;
				}
			}
			else {
				assetId = m_assetRepository.addStaticParticle(std::move(loadedAsset));
			}

			vitru::StaticParticleAsset* active =
				m_assetRepository.findStaticParticle(assetId);

			const bool installed =
				active != nullptr &&
				m_assetRepository.setActiveStaticParticle(assetId) &&
				m_renderer != nullptr &&
				m_renderer->loadParticleStaticAsset(*active);

			if (!installed) {
				m_tesseract.completeTextureMap2DTargetLoad(
					false,
					false,
					vitru::INVALID_ASSET_ID,
					targetName,
					"TARGET LOAD FAILED: " + targetName +
					" | CONFIGURATION LOCKED.");
			}
			else {
				bool ready = !active->mesh.empty() &&
					active->mesh.uvs.size() == active->mesh.positions.size() &&
					!active->materials.empty();

				std::size_t materialIndex = 0;
				if (ready && !active->submeshes.empty()) {
					const std::size_t candidate = static_cast<std::size_t>(
						active->submeshes.front().materialIndex);
					if (candidate < active->materials.size()) materialIndex = candidate;
				}

				if (ready) {
					const std::string& textureId =
						active->materials[materialIndex].baseColorTextureId;
					const vitru::TextureResource* texture =
						textureId.empty() ? nullptr : active->findTexture(textureId);
					ready = texture != nullptr && texture->valid;
				}

				m_tesseract.completeTextureMap2DTargetLoad(
					true,
					ready,
					assetId,
					active->name.empty() ? targetName : active->name,
					ready
					? "TARGET LOADED: " + targetName +
						" | TEXTURE_MAP_2D CONFIGURATION READY."
					: "TARGET LOADED: " + targetName +
						" | UV/TEXTURE PREREQUISITES NOT READY; CONFIGURATION LOCKED.");
			}
		}
	}
	else if (gridRequest.type ==
		GridRequest::RefreshBaseMaterialCatalog) {
		refreshTextureMap2DBaseMaterialCatalog();
	}
	else if (gridRequest.type == GridRequest::SaveCurrent) {
		saveTextureMap2DCurrent();
	}
	else if (gridRequest.type == GridRequest::SaveAs) {
		TextureMap2DWorkspace* workspace =
			m_tesseract.textureMap2DWorkspace();
		std::string suggestedName = gridRequest.suggestedName;
		if (workspace && workspace->target().assetId !=
			vitru::INVALID_ASSET_ID) {
			const vitru::StaticParticleAsset* target =
				m_assetRepository.findStaticParticle(
					workspace->target().assetId);
			if (target && !target->name.empty())
				suggestedName = target->name;
		}
		if (suggestedName.empty()) suggestedName = "Static_Particle";
		beginTextureMap2DTextEntry(
			TextureMapTextPurpose::AssetSaveAs,
			suggestedName);
	}
	else if (gridRequest.type ==
		GridRequest::RequestSurfaceTargetName) {
		beginTextureMap2DTextEntry(
			TextureMapTextPurpose::SurfaceTargetCommit);
	}
	else if (gridRequest.type ==
		GridRequest::RequestSurfaceTargetNameThenSaveAs) {
		beginTextureMap2DTextEntry(
			TextureMapTextPurpose::SurfaceTargetThenSaveAs);
	}

	using Request = SingleParticleWorkspace::HostRequest;
	switch (m_tesseract.takeSingleParticleHostRequest()) {
	case Request::LoadStaticParticle: openStaticParticleLoadPanel(); break;
	case Request::LoadReference: openStaticParticleLoadPanel(StaticAssetJobKind::Reference); break;
	case Request::LoadSubLinkMesh: openStaticParticleLoadPanel(StaticAssetJobKind::SubLinkMesh); break;
	case Request::SaveStaticParticle: openStaticParticleSaveConfirm(""); break;
	case Request::SaveStaticParticleAs: openStaticParticleSaveAsPanel(); break;
	case Request::ExportObj: exportCurrentMeshOBJ(); break;
	case Request::ExportSubLinkObj: exportCurrentMeshOBJ(true); break;
	default: break;
	}
}

bool EuclidEngine::makeCurrentStaticParticleAsset(
	vitru::StaticParticleAsset& output) const {
	if (m_tesseract.singleParticleSubLinkPreviewActive())
		return m_tesseract.captureSingleParticleSubLinkPreviewAsset(output);
	const auto attachVolume = [this](vitru::StaticParticleAsset& asset) {
		std::vector<float> samples;
		if (!m_tesseract.exportSingleParticleVolume(samples)) return false;
		const int3& size = m_tesseract.singleParticleVolumeSize();
		asset.volumetricSource.available = true;
		asset.volumetricSource.file = "volume/base_volume.f32";
		asset.volumetricSource.format = "FLOAT32_SDF";
		asset.volumetricSource.dimensions = {
			static_cast<std::uint32_t>(size.x),
			static_cast<std::uint32_t>(size.y),
			static_cast<std::uint32_t>(size.z)
		};
		asset.volumetricSource.isoValue = 0.0f;
		asset.volumetricSource.samples = std::move(samples);
		return true;
	};

	MarchingCubes* marchingCubes = m_tesseract.singleParticleMarchingCubes();
	if (marchingCubes && marchingCubes->hasTriangleData() &&
		!marchingCubes->getCanonicalMesh().empty()) {
		output = vitru::StaticParticleAsset{};
		output.name = "Static Particle";
		output.mesh = marchingCubes->getCanonicalMesh();
		output.materials.emplace_back();
		output.source.kind = "NATIVE_SP_MCAD";
		output.anchor.particleIndex = 0u;
		output.anchor.pivotMode = vitru::ParticlePivotMode::GroundCenter;
		output.anchor.fitMode = vitru::ParticleFitMode::CollisionSafe;
		output.collision.shape = vitru::CollisionProxy::Shape::Sphere;
		output.collision.radius = m_tesseract.singleParticleRadius();
		output.refreshDerivedData();
		return attachVolume(output) && m_tesseract.captureSingleParticleSubLinks(output);
	}

	const vitru::StaticParticleAsset* active =
		m_assetRepository.activeStaticParticle();
	if (!active) return false;
	output = *active;
	if (m_tesseract.singleParticleHasCommittedGeometry() && !attachVolume(output)) return false;
	return m_tesseract.captureSingleParticleSubLinks(output);
}

void EuclidEngine::exportCurrentMeshOBJ(bool assembly) {
	if (isAnyHostModalActive()) return;

	m_objExportPanel = ViewPort::ObjExportPanelData{};
	m_objExportPanel.mode = ViewPort::ObjExportPanelMode::CONFIRM;
	m_objExportPanel.titleText = "VITRUGEN OBJ EXPORT";
	m_objExportAssembly = assembly;
	m_objExportAssemblyReport.reset();
	m_objExportPanel.confirmText = assembly ? "Export current SUB-LINK pose to .OBJ?" : "Confirm Export .OBJ?";
	m_objExportPanel.yesSelected = true;
	m_objExportPanel.statusText = "Awaiting confirmation";
	m_objExportStage = ObjExportStage::NONE;
	glutDetachMenu(GLUT_RIGHT_BUTTON);
	glutPostRedisplay();
}

void EuclidEngine::appendObjExportLog(const string& line) {
	m_objExportPanel.logLines.push_back(line);
	if (m_objExportPanel.logLines.size() > 64)
		m_objExportPanel.logLines.erase(m_objExportPanel.logLines.begin());
}

void EuclidEngine::failObjExportJob(const string& reason) {
	appendObjExportLog("[EuclidEngine] ERROR: " + reason);
	m_objExportPanel.mode = ViewPort::ObjExportPanelMode::FAILED;
	m_objExportPanel.statusText = reason;
	m_objExportStage = ObjExportStage::NONE;
	m_objExportFutureActive = false;
	glutPostRedisplay();
}

void EuclidEngine::closeObjExportPanel() {
	if (m_objExportFutureActive) return;
	m_objExportPanel = ViewPort::ObjExportPanelData{};
	m_objExportStage = ObjExportStage::NONE;
	m_objExportAssembly = false;
	m_objExportAssemblyReport.reset();
	rebuildMenus();
	glutPostRedisplay();
}

void EuclidEngine::beginObjExportJob() {
	m_objExportPanel.mode = ViewPort::ObjExportPanelMode::WORKING;
	m_objExportPanel.titleText = "VITRUGEN OBJ EXPORT PIPELINE";
	m_objExportPanel.progressPercent = 5;
	m_objExportPanel.spinnerFrame = 0;
	m_objExportPanel.logLines.clear();
	if (m_objExportAssembly) {
		vitru::StaticParticleAsset asset;
		std::array<vitru::SubLinkPreviewPose, vitru::kSubLinkSlotCount> poses{};
		bool fillBase = false;
		if (!m_tesseract.captureSingleParticleSubLinkObjSnapshot(asset, poses, fillBase)) {
			failObjExportJob("Load or commit a valid base mesh before exporting."); return;
		}
		m_objExportPanel.statusText = "Writing posed assembly OBJ / MTL";
		m_objExportPanel.progressPercent = 25;
		m_objExportPanel.logLines.push_back("[OBJ] Exporting one mesh with separate BASE / LINK groups.");
		m_objExportAssemblyReport = std::make_shared<vitru::StaticAssetOperationReport>();
		const auto report = m_objExportAssemblyReport;
		const auto root = m_outputRoot / "OBJ_EXPORTS";
		m_objExportFuture = std::async(std::launch::async,
			[asset = std::move(asset), poses, fillBase, root, report]() {
				return vitru::exportStaticParticleAssemblyObj(asset, poses, fillBase, root, *report);
			});
		m_objExportFutureActive = true;
		m_objExportStage = ObjExportStage::WAIT_FOR_FILE_WRITE;
		m_objExportLastSpinnerMs = glutGet(GLUT_ELAPSED_TIME);
		glutPostRedisplay();
		return;
	}
	m_objExportPanel.statusText = "Preparing Marching Cubes mesh";
	m_objExportStage = ObjExportStage::PREPARE_MESH;
	const int now = glutGet(GLUT_ELAPSED_TIME);
	m_objExportNextStepMs = now + 120;
	m_objExportLastSpinnerMs = now;
	glutPostRedisplay();
}

bool EuclidEngine::handleObjExportModalKeyboard(
	const KeyboardInput::KeyEvent& event) {
	if (!isObjExportModalActive()) return false;
	using Mode = ViewPort::ObjExportPanelMode;

	if (m_objExportPanel.mode == Mode::CONFIRM) {
		switch (event.signal) {
		case KeyboardInput::KEY_W:
		case KeyboardInput::KEY_S:
		case KeyboardInput::KEY_A:
		case KeyboardInput::KEY_D:
			m_objExportPanel.yesSelected = !m_objExportPanel.yesSelected;
			break;
		case KeyboardInput::KEY_1:
			m_objExportPanel.yesSelected = true;
			break;
		case KeyboardInput::KEY_2:
			m_objExportPanel.yesSelected = false;
			break;
		case KeyboardInput::KEY_E:
		case KeyboardInput::KEY_ENTER:
			if (m_objExportPanel.yesSelected) beginObjExportJob();
			else closeObjExportPanel();
			break;
		case KeyboardInput::KEY_Q:
		case KeyboardInput::KEY_ESCAPE:
			closeObjExportPanel();
			break;
		default:
			break;
		}
		return true;
	}

	if (m_objExportPanel.mode == Mode::WORKING) return true;
	if (event.signal == KeyboardInput::KEY_E ||
		event.signal == KeyboardInput::KEY_ENTER ||
		event.signal == KeyboardInput::KEY_Q ||
		event.signal == KeyboardInput::KEY_ESCAPE)
		closeObjExportPanel();
	return true;
}

void EuclidEngine::advanceObjExportJob() {
	using namespace std::chrono;
	const int now = glutGet(GLUT_ELAPSED_TIME);

	if (m_objExportPanel.mode == ViewPort::ObjExportPanelMode::COMPLETE) {
		if (now >= m_objExportCompleteUntilMs) closeObjExportPanel();
		return;
	}
	if (!isObjExportWorking()) return;

	if (now - m_objExportLastSpinnerMs >= 100) {
		m_objExportPanel.spinnerFrame =
			(m_objExportPanel.spinnerFrame + 1) % 4;
		m_objExportLastSpinnerMs = now;
	}

	MarchingCubes* marchingCubes =
		m_tesseract.singleParticleMarchingCubes();

	if (m_objExportStage == ObjExportStage::WAIT_FOR_FILE_WRITE) {
		if (!m_objExportFutureActive || !m_objExportFuture.valid()) {
			failObjExportJob("OBJ writer task became invalid.");
			return;
		}
		if (m_objExportFuture.wait_for(milliseconds(0)) !=
			future_status::ready) return;
		bool succeeded = false;
		try { succeeded = m_objExportFuture.get(); }
		catch (const std::exception& error) {
			failObjExportJob(error.what()); return;
		}
		m_objExportFutureActive = false;
		if (m_objExportAssembly) {
			const auto& report = m_objExportAssemblyReport;
			if (report) {
				for (const auto& warning : report->warnings) appendObjExportLog("[WARN] " + warning);
				for (const auto& error : report->errors) appendObjExportLog("[ERROR] " + error);
			}
			if (!succeeded || !report || report->filesWritten.empty()) {
				failObjExportJob("Assembly OBJ export failed."); return;
			}
			appendObjExportLog("[OBJ] Exported: " + report->filesWritten.front().generic_string());
			appendObjExportLog("[OBJ] Native VSPA and live preview unchanged.");
			m_objExportPanel.progressPercent = 100;
			m_objExportPanel.statusText = "Assembly OBJ export complete";
			m_objExportPanel.mode = ViewPort::ObjExportPanelMode::COMPLETE;
			m_objExportCompleteUntilMs = now + 2800;
			m_objExportStage = ObjExportStage::NONE;
			glutPostRedisplay();
			return; // Never reload the flattened OBJ over the editable root mesh.
		}
		if (!succeeded || !marchingCubes) {
			failObjExportJob("MarchingCubes::exportOBJ() failed.");
			return;
		}

		char line[512];
		snprintf(line, sizeof(line),
			"[MarchingCubes3D] exportOBJ success: '%s' vertices=%zu triangles=%zu normals=YES indexed=YES",
			m_objExportPath.c_str(),
			marchingCubes->getCanonicalMesh().positions.size(),
			marchingCubes->getCanonicalMesh().triangleCount());
		appendObjExportLog(line);
		const vitru::MeshProcessingReport& report =
			marchingCubes->getMeshProcessingReport();
		snprintf(line, sizeof(line),
			"[MeshProcessor] rawV=%zu rawT=%zu finalV=%zu finalT=%zu removed=%zu welded=%zu radius=%.6f",
			report.rawVertexCount, report.rawTriangleCount,
			report.finalVertexCount, report.finalTriangleCount,
			report.removedNonFiniteTriangles +
			report.removedDegenerateTriangles +
			report.removedDuplicateTriangles,
			report.weldedVertexInstances, report.bounds.radius);
		appendObjExportLog(line);
		m_objExportPanel.progressPercent = 70;
		m_objExportPanel.statusText = "OBJ file written";
		m_objExportStage = ObjExportStage::REPORT_FILE_WRITTEN;
		m_objExportNextStepMs = now + 140;
		return;
	}

	if (now < m_objExportNextStepMs) return;
	char line[512];

	switch (m_objExportStage) {
	case ObjExportStage::PREPARE_MESH:
		appendObjExportLog("[EuclidEngine] Marching Cubes initialized.");
		m_objExportPanel.progressPercent = 10;
		m_objExportPanel.statusText = "Extracting Marching Cubes mesh";
		if (!m_tesseract.prepareSingleParticleMarchingCubesExport()) {
			failObjExportJob("No valid Marching Cubes triangle mesh.");
			return;
		}
		marchingCubes = m_tesseract.singleParticleMarchingCubes();
		m_objExportStage = ObjExportStage::REPORT_CLASSIFICATION;
		break;

	case ObjExportStage::REPORT_CLASSIFICATION:
		if (!marchingCubes) { failObjExportJob("Marching Cubes unavailable."); return; }
		snprintf(line, sizeof(line),
			"[MarchingCubes3D] classifyOnly: iso=%.4f, activeVoxels=%u, totalVerts=%u",
			0.0f, marchingCubes->getActiveVoxelCount(),
			marchingCubes->getTotalVertexCount());
		appendObjExportLog(line);
		m_objExportPanel.progressPercent = 20;
		m_objExportPanel.statusText = "Voxel classification complete";
		m_objExportStage = ObjExportStage::REPORT_MC_VBO;
		break;

	case ObjExportStage::REPORT_MC_VBO:
		if (!marchingCubes) { failObjExportJob("Marching Cubes unavailable."); return; }
		snprintf(line, sizeof(line),
			"[MarchingCubes3D] Created mesh VBOs: verts=%u, bytes=%zu each",
			marchingCubes->getAllocatedMeshVertexCount(),
			marchingCubes->getMeshVBOBytesEach());
		appendObjExportLog(line);
		m_objExportPanel.progressPercent = 25;
		m_objExportPanel.statusText = "Marching Cubes VBO ready";
		m_objExportStage = ObjExportStage::REPORT_BOUNDS;
		break;

	case ObjExportStage::REPORT_BOUNDS:
		if (!marchingCubes) { failObjExportJob("Marching Cubes unavailable."); return; }
		appendObjExportLog("[MarchingCubes3D] mesh bounds:");
		if (marchingCubes->hasMeshBounds()) {
			const float3 minValue = marchingCubes->getMeshMin();
			const float3 maxValue = marchingCubes->getMeshMax();
			const float3 centerValue = marchingCubes->getMeshCenter();
			snprintf(line, sizeof(line), "  min    = %.4f %.4f %.4f",
				minValue.x, minValue.y, minValue.z); appendObjExportLog(line);
			snprintf(line, sizeof(line), "  max    = %.4f %.4f %.4f",
				maxValue.x, maxValue.y, maxValue.z); appendObjExportLog(line);
			snprintf(line, sizeof(line), "  center = %.4f %.4f %.4f",
				centerValue.x, centerValue.y, centerValue.z); appendObjExportLog(line);
		}
		else appendObjExportLog("  bounds unavailable");
		m_objExportPanel.progressPercent = 30;
		m_objExportPanel.statusText = "Mesh bounds calculated";
		m_objExportStage = ObjExportStage::REPORT_EXTRACTION;
		break;

	case ObjExportStage::REPORT_EXTRACTION:
		if (!marchingCubes) { failObjExportJob("Marching Cubes unavailable."); return; }
		snprintf(line, sizeof(line),
			"[MarchingCubes3D] extract: activeVoxels=%u, totalVerts=%u, triangles=%u",
			marchingCubes->getActiveVoxelCount(),
			marchingCubes->getTotalVertexCount(),
			marchingCubes->getGeneratedTriangleCount());
		appendObjExportLog(line);
		m_objExportPanel.progressPercent = 40;
		m_objExportPanel.statusText = "Triangle extraction complete";
		m_objExportStage = ObjExportStage::REPORT_ENGINE_EXTRACTION;
		break;

	case ObjExportStage::REPORT_ENGINE_EXTRACTION:
		if (!marchingCubes) { failObjExportJob("Marching Cubes unavailable."); return; }
		snprintf(line, sizeof(line),
			"[EuclidEngine] MC extract complete: verts=%u tris=%u valid=YES",
			marchingCubes->getTotalVertexCount(),
			marchingCubes->getGeneratedTriangleCount());
		appendObjExportLog(line);
		m_objExportPanel.progressPercent = 50;
		m_objExportPanel.statusText = "Preparing file writer";
		m_objExportStage = ObjExportStage::BEGIN_FILE_WRITE;
		break;

	case ObjExportStage::BEGIN_FILE_WRITE: {
		if (!marchingCubes) { failObjExportJob("Marching Cubes unavailable."); return; }
		const fs::path outputPath(m_objExportPath);
		std::error_code error;
		if (!outputPath.parent_path().empty())
			fs::create_directories(outputPath.parent_path(), error);
		if (error) { failObjExportJob("OBJ output directory could not be created."); return; }
		m_objExportPanel.progressPercent = 60;
		m_objExportPanel.statusText = "Writing vertices, normals and faces";
		const string path = m_objExportPath;
		m_objExportFuture = async(launch::async,
			[marchingCubes, path]() {
				return marchingCubes->exportOBJ(path.c_str(), true);
			});
		m_objExportFutureActive = true;
		m_objExportStage = ObjExportStage::WAIT_FOR_FILE_WRITE;
		return;
	}

	case ObjExportStage::REPORT_FILE_WRITTEN:
		snprintf(line, sizeof(line), "[EuclidEngine] Exported OBJ: %s",
			m_objExportPath.c_str());
		appendObjExportLog(line);
		m_objExportPanel.progressPercent = 75;
		m_objExportPanel.statusText = "Preparing OBJ mesh reload";
		m_objExportStage = ObjExportStage::BEGIN_MESH_RELOAD;
		break;

	case ObjExportStage::BEGIN_MESH_RELOAD:
		m_objExportPanel.progressPercent = 80;
		m_objExportPanel.statusText = "Uploading exported mesh";
		m_objExportStage = ObjExportStage::RELOAD_MESH;
		break;

	case ObjExportStage::RELOAD_MESH: {
		if (!m_renderer) { failObjExportJob("Renderer unavailable."); return; }
		if (!marchingCubes) { failObjExportJob("Marching Cubes unavailable."); return; }
		m_renderer->clearParticleMeshOBJ();
		if (!m_renderer->loadParticleMeshOBJ(m_objExportPath.c_str())) {
			failObjExportJob("Generated OBJ could not be reloaded.");
			return;
		}
		snprintf(line, sizeof(line),
			"[EuclidRenderer] OBJ mesh uploaded: vbo=%u vertices=%d bytes=%zu",
			static_cast<unsigned int>(m_renderer->getParticleMeshVBO()),
			static_cast<int>(m_renderer->getParticleMeshVertexCount()),
			m_renderer->getParticleMeshBufferBytes());
		appendObjExportLog(line);

		if (marchingCubes->getCanonicalMesh().bounds.valid) {
			const vitru::MeshBounds& exported =
				marchingCubes->getCanonicalMesh().bounds;
			const glm::vec3 loadedMin = m_renderer->getParticleMeshMin();
			const glm::vec3 loadedMax = m_renderer->getParticleMeshMax();
			const glm::vec3 loadedCenter = m_renderer->getParticleMeshCenter();
			const float loadedExtent = m_renderer->getParticleMeshMaxExtent();
			float delta = fabsf(loadedExtent - exported.maxAxisExtent);
			delta = (std::max)(delta, fabsf(loadedMin.x - exported.min.x));
			delta = (std::max)(delta, fabsf(loadedMin.y - exported.min.y));
			delta = (std::max)(delta, fabsf(loadedMin.z - exported.min.z));
			delta = (std::max)(delta, fabsf(loadedMax.x - exported.max.x));
			delta = (std::max)(delta, fabsf(loadedMax.y - exported.max.y));
			delta = (std::max)(delta, fabsf(loadedMax.z - exported.max.z));
			delta = (std::max)(delta, fabsf(loadedCenter.x - exported.center.x));
			delta = (std::max)(delta, fabsf(loadedCenter.y - exported.center.y));
			delta = (std::max)(delta, fabsf(loadedCenter.z - exported.center.z));
			const size_t loadedTriangles = static_cast<size_t>(
				m_renderer->getParticleMeshVertexCount()) / 3u;
			const bool pass = loadedTriangles ==
				marchingCubes->getCanonicalMesh().triangleCount() &&
				delta <= 1.0e-5f;
			snprintf(line, sizeof(line),
				"[OBJ Roundtrip] triangles=%zu/%zu maxBoundsDelta=%.8f extent=%.6f/%.6f %s",
				loadedTriangles,
				marchingCubes->getCanonicalMesh().triangleCount(),
				delta, loadedExtent, exported.maxAxisExtent,
				pass ? "PASS" : "MISMATCH");
			appendObjExportLog(line);
		}
		m_objExportPanel.statusText = "GPU mesh upload complete";
		m_objExportStage = ObjExportStage::REPORT_MESH_LOADED;
		break;
	}

	case ObjExportStage::REPORT_MESH_LOADED:
		snprintf(line, sizeof(line),
			"[EuclidRenderer] Loaded particle mesh OBJ: %s vertices=%d triangles=%d maxExtent=%.6f",
			m_objExportPath.c_str(),
			static_cast<int>(m_renderer->getParticleMeshVertexCount()),
			static_cast<int>(m_renderer->getParticleMeshVertexCount() / 3),
			m_renderer->getParticleMeshMaxExtent());
		appendObjExportLog(line);
		m_objExportPanel.progressPercent = 90;
		m_objExportPanel.statusText = "Mesh reload verified";
		m_objExportStage = ObjExportStage::ACTIVATE_MESH_MODE;
		break;

	case ObjExportStage::ACTIVATE_MESH_MODE:
		m_tesseract.activateSingleParticleExportedMeshRender();
		appendObjExportLog(
			"[EuclidEngine] SINGLE_PARTICLE render mode automatically set to MESH.");
		m_objExportPanel.progressPercent = 99;
		m_objExportPanel.statusText = "Finalizing export";
		m_objExportStage = ObjExportStage::FINISH;
		break;

	case ObjExportStage::FINISH:
		m_objExportPanel.progressPercent = 100;
		m_objExportPanel.mode = ViewPort::ObjExportPanelMode::COMPLETE;
		m_objExportPanel.statusText = "Export complete";
		m_objExportCompleteUntilMs = now + 1400;
		m_objExportStage = ObjExportStage::NONE;
		glutPostRedisplay();
		return;

	default:
	case ObjExportStage::NONE:
	case ObjExportStage::WAIT_FOR_FILE_WRITE:
		return;
	}

	m_objExportNextStepMs = now + 140;
}

bool EuclidEngine::handleHostModalKeyboard(unsigned char rawKey) {
	if (m_hostModalMode == HostModalMode::Hidden) return false;
	if (m_hostModalMode == HostModalMode::SaveName) {
		const TextEntryAction action = m_hostTextEntry.handleRawKey(rawKey);
		if (action == TextEntryAction::Committed) {
			const std::string enteredName =
				m_hostTextEntry.getNormalizedText();
			if (m_textureMapTextPurpose == TextureMapTextPurpose::None) {
				m_pendingStaticAssetName = enteredName;
				m_hostModalYesSelected = true;
				m_hostModalMode = HostModalMode::SaveConfirm;
				m_hostModalMessage = "Save named asset: " +
					m_pendingStaticAssetName + " ?";
			}
			else {
				TextureMap2DWorkspace* workspace =
					m_tesseract.textureMap2DWorkspace();
				if (!workspace) {
					m_hostModalMode = HostModalMode::Failed;
					m_hostModalMessage =
						"TEXTURE_MAP_2D workspace is unavailable.";
					return true;
				}

				std::string diagnostic;
				if (m_textureMapTextPurpose ==
					TextureMapTextPurpose::SurfaceTargetCommit) {
					if (workspace->completeTextEntry(
						enteredName, false, &diagnostic)) {
						closeHostModal();
					}
					else {
						m_hostTextEntry.beginAssetName(
							"SURFACE TARGET NAME", enteredName, 64);
						m_hostModalMessage = diagnostic;
					}
				}
				else if (m_textureMapTextPurpose ==
					TextureMapTextPurpose::SurfaceTargetThenSaveAs) {
					if (workspace->completeTextEntry(
						enteredName, true, &diagnostic)) {
						m_textureMapSaveAsAwaitingSurfaceName = false;
						m_textureMapSaveAsSurfaceTargetName = enteredName;
						std::string suggestedName = "Static_Particle";
						const vitru::StaticParticleAsset* target =
							m_assetRepository.findStaticParticle(
								workspace->target().assetId);
						if (target && !target->name.empty())
							suggestedName = target->name;
						m_textureMapTextPurpose =
							TextureMapTextPurpose::AssetSaveAs;
						m_hostTextEntry.beginAssetName(
							"STATIC PARTICLE ASSET NAME",
							suggestedName, 64);
						m_hostModalMessage.clear();
					}
					else {
						m_hostTextEntry.beginAssetName(
							"SURFACE TARGET NAME", enteredName, 64);
						m_hostModalMessage = diagnostic;
					}
				}
				else {
					const bool saved = saveTextureMap2DAs(enteredName);
					m_hostModalMode = saved
						? HostModalMode::Complete
						: HostModalMode::Failed;
					m_hostModalMessage = workspace->runtimeStatusMessage();
					if (m_hostModalMessage.empty())
						m_hostModalMessage = saved
							? "SAVE STATIC PARTICLE AS: SUCCESS"
							: "SAVE STATIC PARTICLE AS: FAILED";
					if (!saved)
						m_textureMapSaveAsSurfaceTargetName.clear();
				}
			}
		}
		else if (action == TextEntryAction::Cancelled) {
			m_textureMapSaveAsAwaitingSurfaceName = false;
			m_textureMapSaveAsSurfaceTargetName.clear();
			closeHostModal();
		}
		return true;
	}
	const unsigned char key = static_cast<unsigned char>(std::tolower(rawKey));
	if (m_hostModalMode == HostModalMode::LoadSelect) {
		const int count = static_cast<int>(m_staticAssetCatalog.size());
		if (count > 0 && key == 'w')
			m_hostModalSelectedIndex = (m_hostModalSelectedIndex + count - 1) % count;
		else if (count > 0 && key == 's')
			m_hostModalSelectedIndex = (m_hostModalSelectedIndex + 1) % count;
		else if (count > 0 && (key == 'e' || rawKey == 13)) beginStaticParticleAssetJob();
		else if (key == 'q' || rawKey == 27) closeHostModal();
		return true;
	}
	if (m_hostModalMode == HostModalMode::SaveConfirm) {
		if (key == 'w' || key == 's' || key == 'a' || key == 'd')
			m_hostModalYesSelected = !m_hostModalYesSelected;
		else if (key == 'e' || rawKey == 13) {
			if (m_hostModalYesSelected) beginStaticParticleAssetJob();
			else closeHostModal();
		}
		else if (key == 'q' || rawKey == 27) closeHostModal();
		return true;
	}
	if (m_hostModalMode == HostModalMode::Working) return true;
	if (key == 'e' || key == 'q' || rawKey == 13 || rawKey == 27)
		closeHostModal();
	return true;
}

WorkspacePresentation EuclidEngine::buildHostModalPresentation() const {
	WorkspacePresentation p;
	const auto hostRow = [](const std::string& label,
		const std::string& value, bool selected) {
			WorkspacePanelRow row;
			row.label = label;
			row.value = value;
			row.selectable = true;
			row.selected = selected;
			return row;
	};
	p.panelVisible = true;
	p.workspaceName = "VITRUGEN HOST";
	p.layerLabel = m_textureMapTextPurpose == TextureMapTextPurpose::None
		? "STATIC_PARTICLE_ASSET PERSISTENCE"
		: "TEXTURE_MAP_2D PERSISTENCE";
	p.statusLine = !m_hostModalMessage.empty()
		? m_hostModalMessage
		: m_hostTextEntry.getStatusMessage();
	WorkspacePanelSection section;
	if (m_hostModalMode == HostModalMode::LoadSelect) {
		section.heading = "Select Static Particle:";
		for (std::size_t i = 0; i < m_staticAssetCatalog.size(); ++i)
			section.rows.push_back(hostRow(
				m_staticAssetCatalog[i].displayName,
				m_staticAssetCatalog[i].source,
				static_cast<int>(i) == m_hostModalSelectedIndex));
		p.footerLine1 = "W/S: Select    E: Load";
		p.footerLine2 = "Q / ESC: Cancel";
	}
	else if (m_hostModalMode == HostModalMode::SaveName) {
		section.heading = m_hostTextEntry.getPrompt();
		section.rows.push_back(hostRow("NAME", m_hostTextEntry.getBuffer(), true));
		p.footerLine1 = "Type asset name    ENTER: Continue";
		p.footerLine2 = "ESC: Cancel";
	}
	else if (m_hostModalMode == HostModalMode::SaveConfirm) {
		section.heading = "Confirm Save:";
		section.rows.push_back(hostRow("YES", "", m_hostModalYesSelected));
		section.rows.push_back(hostRow("NO", "", !m_hostModalYesSelected));
		p.footerLine1 = "W/S or A/D: Choose    E: Confirm";
		p.footerLine2 = "Q / ESC: Cancel";
	}
	else {
		section.heading = m_hostModalMode == HostModalMode::Working
			? "Operation In Progress:" : "Operation Result:";
		section.rows.push_back(hostRow(m_hostModalMessage, "", false));
		p.footerLine1 = m_hostModalMode == HostModalMode::Working
			? "Please wait..." : "E / Q / ESC: Close";
		p.statusTone = m_hostModalMode == HostModalMode::Failed
			? WorkspaceStatusTone::Warning : WorkspaceStatusTone::Ready;
	}
	p.sections.push_back(section);
	return p;
}

void EuclidEngine::closeHostModal() {
	if (m_staticAssetFutureActive) return;
	m_hostModalMode = HostModalMode::Hidden;
	m_hostModalMessage.clear();
	m_staticAssetCatalog.clear();
	m_staticAssetJobKind = StaticAssetJobKind::None;
	m_pendingStaticAssetName.clear();
	m_hostTextEntry.reset();
	m_textureMapSaveAsAwaitingSurfaceName = false;
	m_textureMapSaveAsSurfaceTargetName.clear();
	m_textureMapTextPurpose = TextureMapTextPurpose::None;
	rebuildMenus();
}

bool EuclidEngine::isObjExportModalActive() const {

	return m_objExportPanel.mode !=
		ViewPort::ObjExportPanelMode::HIDDEN;
}

bool EuclidEngine::isObjExportWorking() const {
	return m_objExportPanel.mode ==
		ViewPort::ObjExportPanelMode::WORKING;
}

bool EuclidEngine::isAnyHostModalActive() const {
	return isObjExportModalActive() ||
		isStaticParticleAssetModalActive() ||
		m_hostModalMode != HostModalMode::Hidden;
}
