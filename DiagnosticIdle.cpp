#include "DiagnosticIdle.h"
#include "renderer_Euclid.h"
#include "TheArbiter.h"

#include <cmath>
#include <algorithm>
#include <array>

using namespace std;
using namespace glm;

bool DiagnosticIdle::initialize(
	WorkspaceServices& services) {
	
	m_arbiter = services.arbiter;
	
	return
		services.renderer != nullptr &&
		m_arbiter != nullptr;
}

void DiagnosticIdle::enter(WorkspaceServices& services) {
	(void)services;
}

void DiagnosticIdle::exit(WorkspaceServices& services) {
}

void DiagnosticIdle::update(
	const WorkspaceFrameContext& frame,
	WorkspaceServices& services) {
	
	const float dt = frame.deltaTime;
	switch (m_visualTransition) {

	// -----------------------------------------------------
	// NORMAL LAYER 0
	// -----------------------------------------------------
	case VisualTransitionState::Idle:
		if (illuminationEditing()) break;
		
		m_previewRotationDegrees +=
			kPreviewRotationSpeed * dt;

		m_sliceTravel += kSliceCycleSpeed * dt;

		break;

	// -----------------------------------------------------
	// GRID_3D ENTER:
	// keep rotating until the NEXT +Z/front pass.
	// -----------------------------------------------------
	case VisualTransitionState::Grid3D_OrientToFront:

		m_previewRotationDegrees +=
			kTransitionRotationSpeed * dt;

		// Slice animation continues normally while
		// orientation waits for its next pass.
		m_sliceTravel += kTransitionSliceSpeed * dt;

		if (m_previewRotationDegrees >= m_targetRotationDegrees) {

			m_previewRotationDegrees = m_targetRotationDegrees;

			// Find the NEXT XY center crossing:
			//
			// XY sweep occupies cycle 0 -> 1.
			// center occurs at 0.5.
			//
			const float cycle = floor(m_sliceTravel / 3.0f);
			float target = cycle * 3.0f + 0.5f;

			if (target <= m_sliceTravel) {

				target += 3.0f;
			}

			m_targetSliceTravel = target;

			m_visualTransition =
				VisualTransitionState::
				Grid3D_CaptureSlice;
		}

		break;

	// -----------------------------------------------------
	// Wait for XY plane to reach Z = 0.
	// -----------------------------------------------------
	case VisualTransitionState::Grid3D_CaptureSlice:

		m_sliceTravel += kTransitionSliceSpeed * dt;

		if (m_sliceTravel >= m_targetSliceTravel) {

			m_sliceTravel = m_targetSliceTravel;

			m_visualTransition =
				VisualTransitionState::
				Grid3D_HoldCenter;

			m_grid3DEnterComplete = true;
		}

		break;

	// -----------------------------------------------------
	// Hold cube front-facing with XY slice at Z=0
	// while Camera performs its transition.
	// -----------------------------------------------------
	case VisualTransitionState::Grid3D_HoldCenter:

		break;

	// -----------------------------------------------------
	// RETURN:
	// release XY slice from center through remainder
	// of its Z traversal.
	// -----------------------------------------------------
	case VisualTransitionState::Grid3D_ReleaseSlice:

		m_sliceTravel += kSliceCycleSpeed * dt;
		if (m_sliceTravel >= m_targetSliceTravel) {

			m_sliceTravel = m_targetSliceTravel;
			m_visualTransition = VisualTransitionState::Idle;
			m_grid3DReturnComplete = true;
		}

		break;

	// -----------------------------------------------------
	// GRID_2D ENTER: preserve forward CCW motion and capture
	// the strictly next front-facing pass.
	// -----------------------------------------------------
	case VisualTransitionState::Grid2D_OrientToFront:
		m_previewRotationDegrees += kTransitionRotationSpeed * dt;
		m_sliceTravel += kTransitionSliceSpeed * dt;
		if (m_previewRotationDegrees >= m_targetRotationDegrees) {
			m_previewRotationDegrees = m_targetRotationDegrees;

			// XY occupies [cycle*3, cycle*3+1].  Wait for the
			// strictly next start at its -Z face.
			float target = floor(m_sliceTravel / 3.0f) * 3.0f;
			if (target <= m_sliceTravel) target += 3.0f;
			m_targetSliceTravel = target;
			m_visualTransition =
				VisualTransitionState::Grid2D_WaitForXYStart;
		}
		break;

	case VisualTransitionState::Grid2D_WaitForXYStart:
		m_sliceTravel += kTransitionSliceSpeed * dt;
		if (m_sliceTravel >= m_targetSliceTravel) {
			m_sliceTravel = m_targetSliceTravel;
			m_grid2DPlaneProgress = 0.0f;
			m_visualTransition =
				VisualTransitionState::Grid2D_SweepToFront;
		}
		break;

	case VisualTransitionState::Grid2D_SweepToFront:
		m_grid2DPlaneProgress = std::min(
			1.0f,
			m_grid2DPlaneProgress + kTransitionSliceSpeed * dt);
		m_sliceTravel = m_targetSliceTravel + m_grid2DPlaneProgress;
		if (m_grid2DPlaneProgress >= 1.0f) {
			m_visualTransition = VisualTransitionState::Grid2D_HoldFront;
			m_grid2DEnterComplete = true;
		}
		break;

	case VisualTransitionState::Grid2D_HoldFront:
		break;

	case VisualTransitionState::Grid2D_ReturnSweep:
		m_grid2DPlaneProgress = std::max(
			0.0f,
			m_grid2DPlaneProgress - kTransitionSliceSpeed * dt);
		m_sliceTravel = m_targetSliceTravel + m_grid2DPlaneProgress;
		if (m_grid2DPlaneProgress <= 0.0f) {
			m_sliceTravel = m_targetSliceTravel;
			m_visualTransition = VisualTransitionState::Idle;
			m_grid2DReturnComplete = true;
		}
		break;
	}
}

void DiagnosticIdle::render(
	const WorkspaceFrameContext& frame,
	WorkspaceServices& services) {

	if (!services.renderer) return;

	EuclidRenderer& renderer = *services.renderer;
	const auto grid = renderer.workspaceGrid();
	const float boxSize = static_cast<float>(renderer.getSimBoxSize());
	
	EuclidRenderer::GridDisplay display;
	display.boundary = true;
	display.majorGrid = true;
	display.minorGrid = false;
	display.axes = true;

	glPushMatrix();

	const float visualRotation = fmod(m_previewRotationDegrees, 360.0f);
	glRotatef(visualRotation, 0.0f, 1.0f, 0.0f);

	const bool grid2DPlanarVisual =
		m_visualTransition == VisualTransitionState::Grid2D_SweepToFront ||
		m_visualTransition == VisualTransitionState::Grid2D_HoldFront ||
		m_visualTransition == VisualTransitionState::Grid2D_ReturnSweep;

	if (grid2DPlanarVisual) {
		const float planePosition =
			grid.origin.z + boxSize * m_grid2DPlaneProgress;

		// The visible interval shrinks from the moving plane toward
		// +Z during entry and grows through the same primitive on return.
		renderer.drawUniformGridZRange(
			grid,
			planePosition,
			grid.origin.z + boxSize,
			display
		);

		renderer.drawGridPlane(
			grid,
			EuclidRenderer::GridPlane::PLANE_XY,
			planePosition,
			false
		);

		glPopMatrix();
		return;
	}
	
	// UniformGrid
	renderer.drawUniformGrid(grid, display);

	float sliceCycle = fmod(m_sliceTravel, 3.0f);
	if (sliceCycle < 0.0f) sliceCycle += 3.0f;

	const int segment =
		std::min(2, static_cast<int>(sliceCycle));

	const float local = sliceCycle -
		static_cast<float>(segment);
	// ---------------------------------------------------------
	// GOLD moves by logical grid slices, not arbitrary floating
	// world distance.
	//
	// 64 cells:
	//     offset range = -32 ... +32
	// ---------------------------------------------------------
	const int halfSlice = grid.dimensions.x / 2;

	const int sliceOffset =
		static_cast<int>(round(-halfSlice +
			local * static_cast<float>(halfSlice * 2)));

	const int sliceIndex =
		std::clamp(halfSlice + sliceOffset, 0, grid.dimensions.x);

	EuclidRenderer::GridPlane plane =
		EuclidRenderer::GridPlane::PLANE_XY;

	float planePosition = 0.0f;

	switch (segment) {
	case 0:
		// XY plane moves through Z
		plane = EuclidRenderer::GridPlane::PLANE_XY;

		planePosition = grid.origin.z +
			static_cast<float>(sliceIndex) * grid.cellSize.z;

		break;

	case 1:
		// XZ plane moves through Y
		plane = EuclidRenderer::GridPlane::PLANE_XZ;

		planePosition = grid.origin.y +
			static_cast<float>(sliceIndex) * grid.cellSize.y;

		break;

	default:
		// YZ plane moves through X
		plane = EuclidRenderer::GridPlane::PLANE_YZ;

		planePosition = grid.origin.x +
			static_cast<float>(sliceIndex) * grid.cellSize.x;

		break;
	}

	// slice
	renderer.drawGridPlane(grid, plane, planePosition, false);
	glPopMatrix();
}

bool DiagnosticIdle::handleInput(
	const WorkspaceInputEvent& input,
	WorkspaceServices& services) {

	if (!m_arbiter) m_arbiter = services.arbiter;
	if (!m_arbiter) return false;

	// ---------------------------------------------------------
	// The root cartridge supplies Layer-0 meaning for the
	// generic actions translated by TheArbiter.
	// ---------------------------------------------------------
	if (m_arbiter->isGlobalShell()) {

		switch (input.action) {

		// --- W
		case WorkspaceInputAction::Previous:
			moveGlobalShellCursor(-1);
			return true;

		// --- S
		case WorkspaceInputAction::Next:
			moveGlobalShellCursor(+1);
			return true;

		// --- A
		case WorkspaceInputAction::Decrease:
			adjustGlobalShellValue(-1);
			return true;

		// --- D
		case WorkspaceInputAction::Increase:
			adjustGlobalShellValue(+1);
			return true;

		// --- E
		case WorkspaceInputAction::Activate:
			if (selectedShellRow() != GlobalShellRow::Configure)
				return true;
			
			if (idleSelected()) {
				// IDLE edits the global settings without entering a workspace.
				if (m_requestedSimBoxSize == vitru::kWorkspaceGrid.boxSize)
					m_shellCursor = 0;
				return true;
			}

			// Unavailable box sizes are IDLE previews only. The active grid
			// stays at the supported size and never blocks domain entry.
			m_arbiter->requestEnterDomain(m_arbiter->getWorkspaceDomain());
			return true;

		case WorkspaceInputAction::Back:
			return true;

		default:
			return false;
		}
	}

	// No domain cartridge is migrated yet.  Permit only the
	// structural return to Layer 0 while DiagnosticIdle remains
	// the active fallback cartridge.
	if (m_arbiter->isDomainSelection() &&
		input.action == WorkspaceInputAction::Back) {

		m_arbiter->requestReturnToGlobalShell(m_arbiter->getWorkspaceDomain());
		return true;
	}

	return false;
}

WorkspacePresentation
DiagnosticIdle::buildPresentation() const {

	WorkspacePresentation presentation;
	presentation.panelVisible = true;

	// ---------------------------------------------------------
	// DiagnosticIdle remains inserted while Layer-1 cartridges
	// are intentionally outside this sprint.  The structural
	// transition is still recorded by TheArbiter, and this small
	// fallback makes that boundary explicit without implementing
	// any domain workspace behavior.
	// ---------------------------------------------------------
	if (m_arbiter && !m_arbiter->isGlobalShell()) {

		presentation.workspaceName =
			string("LAYER 1 -> ") + 
			selectedEnvironmentName() +
			" WORKSPACE CONFIGURATION";

		presentation.statusLine =
			string(selectedEnvironmentName()) + " cartridge is not migrated.";

		presentation.statusTone = WorkspaceStatusTone::Warning;
		presentation.footerLine1 = "Q: Back one layer";
		presentation.footerLine2 = "ESC: Exit";
		return presentation;
	}

	presentation.workspaceName = "LAYER 0 -> GLOBAL SHELL CONFIG";
	auto& section = presentation.sections.emplace_back();
	const auto selected = selectedShellRow();

	for (const auto row : globalShellRows()) {

		const auto number = section.rows.size() + 1;
		auto& item = section.rows.emplace_back();
		item.label = "[" + to_string(number) + "]: ";
		item.selectable = true;
		item.selected = row == selected;

		switch (row) {
		case GlobalShellRow::Domain:
			item.label += "DOMAIN SELECTION";
			item.value = selectedEnvironmentName();
			break;
		case GlobalShellRow::SimulationBox:
			item.label += "SIMULATION BOX SIZE";
			item.value = to_string(m_requestedSimBoxSize);
			break;
		case GlobalShellRow::GlobalIllumination:
			item.label += "GLOBAL ILLUMINATION";
			item.value = to_string(m_globalIlluminationDeg) + " DEG";
			break;
		case GlobalShellRow::Configure:
			item.label += "E TO CONFIG GLOBAL SHELL";
			break;
		}
	}

	if (idleSelected()) {
		presentation.statusTone = WorkspaceStatusTone::Warning;
		presentation.statusLine = "IDLE selected: configure global shell environment.";

		if (m_requestedSimBoxSize != vitru::kWorkspaceGrid.boxSize) {
			presentation.statusLine = "Box size " + to_string(m_requestedSimBoxSize) +
				" unavailable. Active size is " + to_string(vitru::kWorkspaceGrid.boxSize) + ".";
		}
	}
	else {
		presentation.statusTone = WorkspaceStatusTone::Ready;
		presentation.statusLine = "READY: GLOBAL SHELL CONFIGURATION VALID.";
	}

	presentation.footerLine1 = "W/S: Select row    A/D: Change value    E/ENTER: Configure";
	presentation.footerLine2 = "ESC: Exit";

	return presentation;
}

void DiagnosticIdle::beginGrid3DEnterTransition() {

	m_grid3DEnterComplete = false;
	m_grid3DReturnComplete = false;
	const float revolution = floor(m_previewRotationDegrees / 360.0f);

	// Strictly NEXT pass
	m_targetRotationDegrees = (revolution + 1.0f) * 360.0f;
	m_visualTransition = VisualTransitionState::Grid3D_OrientToFront;
}

void DiagnosticIdle::beginGrid3DReturnTransition() {

	m_grid3DReturnComplete = false;
	// Cube remains exactly front-facing.
	//
	// m_sliceTravel was deliberately frozen at
	// an XY center crossing during entry.
	//
	// Continue from center to end of that XY pass.
	m_targetSliceTravel = m_sliceTravel + 0.5f;
	m_visualTransition =VisualTransitionState::Grid3D_ReleaseSlice;
}

void DiagnosticIdle::beginGrid2DEnterTransition() {
	m_grid2DEnterComplete = false;
	m_grid2DReturnComplete = false;
	m_grid2DPlaneProgress = 0.0f;

	const float revolution = floor(m_previewRotationDegrees / 360.0f);
	m_targetRotationDegrees = (revolution + 1.0f) * 360.0f;
	m_visualTransition = VisualTransitionState::Grid2D_OrientToFront;
}

void DiagnosticIdle::beginGrid2DReturnTransition() {
	m_grid2DReturnComplete = false;
	m_grid2DPlaneProgress = 1.0f;

	// Reconstruct from the same complete XY pass that was captured
	// on entry, ending at -Z before ordinary idle cycling resumes.
	m_targetSliceTravel = floor(m_sliceTravel / 3.0f) * 3.0f;
	m_sliceTravel = m_targetSliceTravel + 1.0f;
	m_visualTransition = VisualTransitionState::Grid2D_ReturnSweep;
}

const char* DiagnosticIdle::selectedEnvironmentName() const {
	if (!m_arbiter) return "IDLE";

	switch (m_arbiter->getWorkspaceDomain()) {

	case TheArbiter::WorkspaceDomain::NONE:
		return "IDLE";

	case TheArbiter::WorkspaceDomain::GRID_2D:
		return "GRID_2D";

	case TheArbiter::WorkspaceDomain::GRID_3D:
		return "GRID_3D";

	case TheArbiter::WorkspaceDomain::SIMCAD_4D:
		return "SIMCAD_4D";
	}

	return "IDLE";
}

bool DiagnosticIdle::idleSelected() const {
	return !m_arbiter ||
		m_arbiter->getWorkspaceDomain() == TheArbiter::WorkspaceDomain::NONE;
}

bool DiagnosticIdle::illuminationEditing() const {
	return m_arbiter &&
		m_arbiter->isGlobalShell() &&
		m_visualTransition == VisualTransitionState::Idle &&
		idleSelected() &&
		selectedShellRow() == GlobalShellRow::GlobalIllumination;
}

bool DiagnosticIdle::allowsInputRepeat(const WorkspaceInputEvent& input) const {
	return illuminationEditing() &&
		(input.action == WorkspaceInputAction::Decrease ||
			input.action == WorkspaceInputAction::Increase);
}

const vector<DiagnosticIdle::GlobalShellRow>& DiagnosticIdle::globalShellRows() const {
	using Row = GlobalShellRow;
	static const vector<Row> idle{
		Row::Domain,
		Row::SimulationBox,
		Row::GlobalIllumination,
		Row::Configure
	};

	static const vector<Row> standard{
		Row::Domain,
		Row::Configure
	};

	return idleSelected()
		? idle
		: standard;
}

DiagnosticIdle::GlobalShellRow DiagnosticIdle::selectedShellRow() const {
	const auto& rows = globalShellRows();
	return m_shellCursor < rows.size()
		? rows[m_shellCursor]
		: rows.front();
}

void DiagnosticIdle::cycleEnvironment(int direction) {

	if (!m_arbiter || direction == 0) return;
	using Domain = TheArbiter::WorkspaceDomain;

	static constexpr array domains{
		Domain::NONE,
		Domain::GRID_2D,
		Domain::GRID_3D,
		Domain::SIMCAD_4D
	};

	const auto current = find(
		domains.begin(),
		domains.end(),
		m_arbiter->getWorkspaceDomain()
	);

	const auto index = static_cast<size_t>(current - domains.begin());

	const auto step =
		direction < 0
		? domains.size() - 1
		: 1;

	m_arbiter->setWorkspaceDomain(domains[(index + step) % domains.size()]);
	m_shellCursor = 0;
}

void DiagnosticIdle::moveGlobalShellCursor(int direction) {
	if (direction == 0) return;
	const auto count = globalShellRows().size();

	const auto step =
		direction < 0
		? count - 1
		: 1;

	if (m_shellCursor >= count) m_shellCursor = 0;
	m_shellCursor = (m_shellCursor + step) % count;
}

void DiagnosticIdle::adjustGlobalShellValue(int direction) {
	if (direction == 0) return;

	switch (selectedShellRow()) {

	case GlobalShellRow::Domain:
		cycleEnvironment(direction);
		break;

	case GlobalShellRow::SimulationBox:
		m_requestedSimBoxSize = vitru::cycleBoxSize(m_requestedSimBoxSize, direction);
		break;

	case GlobalShellRow::GlobalIllumination:
		m_globalIlluminationDeg += direction < 0 
			? -1 
			: 1;
		if (m_globalIlluminationDeg < 0) m_globalIlluminationDeg = 360;
		if (m_globalIlluminationDeg > 360) m_globalIlluminationDeg = 0;
		break;

	case GlobalShellRow::Configure:
		break;
	}
}
