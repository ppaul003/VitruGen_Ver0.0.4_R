#include "DiagnosticIdle.h"
#include "renderer_Euclid.h"
#include "TheArbiter.h"
#include "Camera.h"

#include <cmath>
#include <algorithm>
#include <array>

using namespace std;
using namespace glm;

bool DiagnosticIdle::initialize(
	WorkspaceServices& services) {
	
	m_arbiter = services.arbiter;
	if (!services.renderer || !m_arbiter) return false;
	for (const auto& preset : vitru::kBoxPresets) {
		if (preset.available() && preset.boxSize == services.renderer->getSimBoxSize() &&
			preset.dimension == services.renderer->getGridDimSize() &&
			preset.majorEvery == services.renderer->getGridMajorEvery()) {
			m_lightStage = LightStage::Off;
			services.renderer->setGlobalIllumination(m_illumination);
			m_activePreset = m_requestedPreset = preset;
			m_boxResizePhase = BoxResizePhase::Idle;
			return true;
		}
	}
	return false;
}

void DiagnosticIdle::enter(WorkspaceServices& services) {
	(void)services;
}

void DiagnosticIdle::exit(WorkspaceServices& services) {
	if (illuminationEditing()) endIlluminationEdit(services);
}

void DiagnosticIdle::update(
	const WorkspaceFrameContext& frame,
	WorkspaceServices& services) {
	
	const float dt = std::isfinite(frame.deltaTime) ? std::max(0.0f, frame.deltaTime) : 0.0f;
	if (boxResizeActive()) {
		m_previewRotationDegrees += kPreviewRotationSpeed * dt;
		updateBoxResize(dt, services);
		return;
	}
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

	if (illuminationEditing()) {
		// Keep the box and gizmo under the same Y view. Hide the paused scanner
		// so its bright plane doesn't obscure the marker or the shading preview.
		display.axes = false;
		renderer.drawUniformGrid(grid, display);
		renderer.drawGlobalLightProxy(m_lightDraft);
		glPopMatrix();
		return;
	}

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
	
	// Temporary extents never mutate the committed model grid.
	const auto visualGrid = [&](float extent, int resolution) {
		EuclidRenderer::UniformGrid result = grid;
		result.dimensions = ivec3(resolution);
		result.origin = vec3(-extent * 0.5f);
		result.cellSize = vec3(extent / static_cast<float>(resolution));
		// Keep the eight major intervals stable as the visual resolution changes.

		result.majorEvery = std::max(
			1,
			static_cast<int>(round(static_cast<float>(resolution * m_activePreset.majorEvery) / m_activePreset.dimension))
		);

		return result;
	};

	EuclidRenderer::UniformGrid planeGrid = grid;

	if (boxResizeActive()) {
		using Phase = BoxResizePhase;
		display.boundary = false;
		const auto newGrid = visualGrid(m_visualGridSize, m_visualGridDim);
		const auto oldGrid = visualGrid(static_cast<float>(m_activePreset.boxSize), m_activePreset.dimension);
		const float fromHalf = m_activePreset.boxSize * 0.5f;
		const float toHalf = m_nextPreset.boxSize * 0.5f;
		const bool sweep = m_boxResizePhase == Phase::ExpandPlaneSweep || m_boxResizePhase == Phase::ShrinkPlaneSweep;
		const bool outerReveal = m_boxResizePhase == Phase::RevealOuterGrid;
		const bool reposition = m_boxResizePhase == Phase::RepositionOuterSlice;
		const bool reducingBoundary = m_boxResizePhase == Phase::ShrinkBoundary && m_activePreset.dimension != m_nextPreset.dimension;

		if (sweep) {
			display.axes = false;
			renderer.drawUniformGridZRange(oldGrid, m_visualPlanePosition, fromHalf, display);
			const float lowerZ = m_boxResizePhase == Phase::ExpandPlaneSweep ? -fromHalf : -m_visualGridSize * 0.5f;
			renderer.drawUniformGridZRange(newGrid, lowerZ, m_visualPlanePosition, display);
		}
		else if (reposition || outerReveal) {
			display.axes = false;
			// Retain the newly seeded central slabs while revealing the outer
			// volume from -Z to +Z. Disjoint ranges avoid double blending.
			if (outerReveal) renderer.drawUniformGridZRange(newGrid, -toHalf, m_visualPlanePosition, display);
			const float remainingStart = outerReveal ? std::max(-fromHalf, m_visualPlanePosition) : -fromHalf;
			renderer.drawUniformGridZRange(newGrid, remainingStart, fromHalf, display);
		}
		else renderer.drawUniformGrid(newGrid, display);
		renderer.drawGridBoundary(visualGrid(m_visualBoundarySize, m_visualGridDim));

		// Retain the old inner cube during expansion, and the destination
		// inner cube during shrink, until both boundaries coincide.
		if (m_visualBoundarySize > m_visualInnerSize)
			renderer.drawGridBoundary(visualGrid(m_visualInnerSize, m_visualGridDim));
		planeGrid = visualGrid(m_visualPlaneSize, m_visualGridDim);

		if (sweep || reposition || outerReveal || reducingBoundary) {
			if (!display.axes) renderer.drawGridAxes(newGrid);
			renderer.drawGridPlane(planeGrid, EuclidRenderer::PLANE_XY, m_visualPlanePosition, false);
			glPopMatrix();
			return;
		}
	}
	else {
		renderer.drawUniformGrid(grid, display);
	}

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
	const int halfSlice = planeGrid.dimensions.x / 2;

	const int sliceOffset =
		static_cast<int>(round(-halfSlice +
			local * static_cast<float>(halfSlice * 2)));

	const int sliceIndex =
		std::clamp(halfSlice + sliceOffset, 0, planeGrid.dimensions.x);

	EuclidRenderer::GridPlane plane =
		EuclidRenderer::GridPlane::PLANE_XY;

	float planePosition = 0.0f;

	switch (segment) {
	case 0:
		// XY plane moves through Z
		plane = EuclidRenderer::GridPlane::PLANE_XY;

		planePosition = planeGrid.origin.z +
			static_cast<float>(sliceIndex) * planeGrid.cellSize.z;

		break;

	case 1:
		// XZ plane moves through Y
		plane = EuclidRenderer::GridPlane::PLANE_XZ;

		planePosition = planeGrid.origin.y +
			static_cast<float>(sliceIndex) * planeGrid.cellSize.y;

		break;

	default:
		// YZ plane moves through X
		plane = EuclidRenderer::GridPlane::PLANE_YZ;

		planePosition = planeGrid.origin.x +
			static_cast<float>(sliceIndex) * planeGrid.cellSize.x;

		break;
	}

	// slice
	renderer.drawGridPlane(planeGrid, plane, planePosition, false);
	glPopMatrix();
}

bool DiagnosticIdle::handleInput(
	const WorkspaceInputEvent& input,
	WorkspaceServices& services) {

	if (!m_arbiter) m_arbiter = services.arbiter;
	if (!m_arbiter) return false;
	if (boxResizeActive()) return true;
	if (illuminationEditing()) {
		editIllumination(input.action, services);
		return true;
	}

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
			if (selectedShellRow() == GlobalShellRow::GlobalIllumination &&
				m_visualTransition == VisualTransitionState::Idle) {
				m_lightDraft = m_illumination;
				m_lightStage = LightStage::TiltRing;
				if (services.camera) services.camera->setIlluminationInspection(true);
				return true;
			}
			if (selectedShellRow() != GlobalShellRow::Configure)
				return true;
			
			if (idleSelected()) {
				if (!m_requestedPreset.available()) return true;
				if (m_requestedPreset.boxSize == m_activePreset.boxSize)
					m_shellCursor = 0;
				else if (services.renderer)
					startNextResizeStep();
				return true;
			}

			// Enter using the committed grid, even if IDLE has an unapplied choice.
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
			item.value = to_string(m_requestedPreset.boxSize);
			break;
		case GlobalShellRow::GlobalIllumination:
			item.label += "GLOBAL ILLUMINATION";
			item.value = to_string(illuminationEditing() ? m_lightDraft.angleDeg :
				m_illumination.angleDeg) + " DEG";
			break;
		case GlobalShellRow::Configure:
			item.label += "E TO CONFIG GLOBAL SHELL";
			break;
		}
	}

	if (illuminationEditing()) {
		const bool tilt = m_lightStage == LightStage::TiltRing;
		auto& controls = presentation.sections.emplace_back();
		controls.heading = tilt ? "LIGHT SETUP   1/2    TILT RING" : "LIGHT SETUP   2/2    PLACE LIGHT";
		controls.rows.push_back({ "RING TILT (X)", to_string(m_lightDraft.tiltDeg) + " DEG", false, tilt });
		controls.rows.push_back({ "LIGHT ANGLE", to_string(m_lightDraft.angleDeg) + " DEG", false, !tilt });
		controls.rows.push_back({ "VIEW (Y)", to_string(vitru::GlobalIllumination::wrap(
			static_cast<int>(std::round(m_previewRotationDegrees)))) + " DEG" });
		presentation.statusTone = WorkspaceStatusTone::Caution;
		presentation.statusLine = tilt ? "E: Set ring     Q: Cancel" : "E: Save light     Q: Back to ring";
		presentation.footerLine1 = tilt ? "A/D: Rotate view     W/S: Tilt ring around X" :
			"A/D: Rotate view     W/S: Move light on ring";
		presentation.footerLine2 = "ESC: Exit";
		return presentation;
	}

	if (boxResizeActive()) {
		presentation.statusLine = m_nextPreset.boxSize > m_activePreset.boxSize
			? "AUTO: Increasing Simulation Box..." : "AUTO: Decreasing Simulation Box...";
		presentation.statusTone = presentation.frameTone = WorkspaceStatusTone::Transition;
		presentation.statusBlink = presentation.frameBlink = true;
	}
	else if (!idleSelected()) {
		presentation.statusTone = WorkspaceStatusTone::Ready;
		presentation.statusLine = "READY: GLOBAL SHELL CONFIGURATION VALID.";
	}
	else if (selected == GlobalShellRow::GlobalIllumination) {
		presentation.statusLine = "E: Edit light     Ring tilt: " + to_string(m_illumination.tiltDeg) + " DEG";
		presentation.statusTone = WorkspaceStatusTone::Ready;
	}
	else if (selected == GlobalShellRow::SimulationBox || selected == GlobalShellRow::Configure) {
		if (!m_requestedPreset.available()) {
			presentation.statusLine = "SIM SIZE UNAVAILABLE";
			presentation.statusTone = WorkspaceStatusTone::Warning;
		}
		else {
			const bool ready = m_requestedPreset.boxSize == m_activePreset.boxSize;
			presentation.statusLine = (ready ? "SIM SIZE READY: " : "SIM SIZE SELECT: ") +
				to_string(m_requestedPreset.boxSize) + " (" + to_string(m_requestedPreset.dimension) + "^3)";
			presentation.statusTone = ready ? WorkspaceStatusTone::Ready : WorkspaceStatusTone::Transition;
		}
	}
	else {
		presentation.statusTone = WorkspaceStatusTone::Warning;
		presentation.statusLine = "IDLE selected: configure global shell environment.";
	}

	presentation.footerLine1 = "W/S: Select row    A/D: Change value    E/ENTER: Configure";
	presentation.footerLine2 = "ESC: Exit";

	return presentation;
}

void DiagnosticIdle::startNextResizeStep() {
	// The target stays fixed under the input lock. Walk one adjacent preset
	// per commit so a 4 -> 32 request always visits 8, then 16.
	const int direction = m_requestedPreset.boxSize > m_activePreset.boxSize ? 1 : -1;
	m_nextPreset = vitru::cycleBoxPreset(m_activePreset, direction);
	m_visualBoundarySize = m_visualGridSize = m_visualPlaneSize = static_cast<float>(m_activePreset.boxSize);
	m_visualInnerSize = static_cast<float>(std::min(m_activePreset.boxSize, m_nextPreset.boxSize));
	m_visualGridDim = m_activePreset.dimension;
	m_visualPlanePosition = 0.0f;
	m_sweepProgress = 0.0f;
	m_resizePhaseElapsed = 0.0f;
	m_boxResizePhase = BoxResizePhase::SetHold;
}

void DiagnosticIdle::waitForSliceStart(BoxResizePhase phase) {
	m_boxResizePhase = phase;
	m_resizePhaseElapsed = 0.0f;
	m_resizeSliceStart = (std::floor(m_sliceTravel / 3.0f) + 1.0f) * 3.0f;
}

void DiagnosticIdle::waitForSliceCenter(BoxResizePhase phase) {
	m_boxResizePhase = phase;
	m_resizePhaseElapsed = 0.0f;
	// Strictly future XY -Z -> 0 crossing, including requests made after
	// the current XY midpoint or during XZ/YZ. Clamp to it on crossing.
	m_resizeSliceCenter = (std::floor((m_sliceTravel - 0.5f) / 3.0f) + 1.0f) * 3.0f + 0.5f;
}

void DiagnosticIdle::updateBoxResize(float dt, WorkspaceServices& services) {
	using Phase = BoxResizePhase;
	if (services.camera) services.camera->updatePoseTransition(dt);
	m_resizePhaseElapsed += dt;
	const auto next = [&](Phase phase) {
		m_boxResizePhase = phase;
		m_resizePhaseElapsed = 0.0f;
	};
	const auto moveCamera = [&]() {
		if (services.camera) services.camera->beginWorkspaceResize(
			static_cast<float>(m_nextPreset.boxSize) / vitru::kWorkspaceGrid.boxSize, kResizeStageDuration);
	};
	const auto animate = [&](float& extent) {
		const float t = std::clamp(m_resizePhaseElapsed / kResizeStageDuration, 0.0f, 1.0f);
		extent = mix(static_cast<float>(m_activePreset.boxSize), static_cast<float>(m_nextPreset.boxSize),
			t * t * (3.0f - 2.0f * t));
		return t >= 1.0f;
	};
	const bool changesResolution = m_activePreset.dimension != m_nextPreset.dimension;
	switch (m_boxResizePhase) {
	case Phase::SetHold:
		m_sliceTravel += kSliceCycleSpeed * dt;
		if (m_resizePhaseElapsed < kResizeHoldDuration) break;
		if (m_nextPreset.boxSize > m_activePreset.boxSize) {
			next(Phase::ExpandBoundary);
			moveCamera();
		}
		else if (changesResolution) {
			waitForSliceStart(Phase::WaitForShrinkSliceStart);
		}
		else waitForSliceCenter(Phase::WaitForShrinkSliceCenter);
		break;
	case Phase::ExpandBoundary:
		m_sliceTravel += kSliceCycleSpeed * dt;
		if (animate(m_visualBoundarySize)) {
			if (changesResolution) waitForSliceStart(Phase::WaitForExpandSliceStart);
			else waitForSliceCenter(Phase::WaitForExpandSliceCenter);
		}
		break;
	case Phase::WaitForExpandSliceStart:
	case Phase::WaitForShrinkSliceStart: {
		const float previous = m_sliceTravel;
		m_sliceTravel += kSliceCycleSpeed * dt;
		if (previous < m_resizeSliceStart && m_sliceTravel >= m_resizeSliceStart) {
			m_sliceTravel = m_resizeSliceStart;
			m_visualPlanePosition = -m_activePreset.boxSize * 0.5f;
			next(m_nextPreset.boxSize > m_activePreset.boxSize ? Phase::ExpandPlaneSweep : Phase::ShrinkPlaneSweep);
		}
		break;
	}
	case Phase::ExpandPlaneSweep:
	case Phase::ShrinkPlaneSweep: {
		m_sweepProgress = std::clamp(m_resizePhaseElapsed / kResizeSweepDuration, 0.0f, 1.0f);
		const float eased = m_sweepProgress * m_sweepProgress * (3.0f - 2.0f * m_sweepProgress);
		m_visualPlaneSize = m_visualGridSize = mix(static_cast<float>(m_activePreset.boxSize),
			static_cast<float>(m_nextPreset.boxSize), eased);
		// Intermediate dimensions belong only to this sweep.
		m_visualGridDim = static_cast<int>(std::round(mix(static_cast<float>(m_activePreset.dimension),
			static_cast<float>(m_nextPreset.dimension), eased)));
		m_visualPlanePosition = (m_sweepProgress - 0.5f) * m_activePreset.boxSize;
		m_sliceTravel = m_resizeSliceStart + m_sweepProgress;
		if (m_sweepProgress >= 1.0f) {
			if (m_boxResizePhase == Phase::ExpandPlaneSweep) {
				next(Phase::RepositionOuterSlice);
			}
			else {
				// Keep the old outer cube in frame throughout the 16 -> 8 sweep.
				next(Phase::ShrinkBoundary);
				moveCamera();
			}
		}
		break;
	}
	case Phase::RepositionOuterSlice: {
		const float t = std::clamp(m_resizePhaseElapsed / kSliceRepositionDuration, 0.0f, 1.0f);
		m_visualPlanePosition = mix(m_activePreset.boxSize * 0.5f, -m_nextPreset.boxSize * 0.5f,
			t * t * (3.0f - 2.0f * t));
		if (t >= 1.0f) { m_sweepProgress = 0.0f; next(Phase::RevealOuterGrid); }
		break;
	}
	case Phase::RevealOuterGrid:
		m_sweepProgress = std::clamp(m_resizePhaseElapsed / kResizeSweepDuration, 0.0f, 1.0f);
		m_visualPlanePosition = (m_sweepProgress - 0.5f) * m_nextPreset.boxSize;
		if (m_sweepProgress >= 1.0f) completeBoxResize(services);
		break;
	case Phase::WaitForExpandSliceCenter:
	case Phase::WaitForShrinkSliceCenter: {
		const float previous = m_sliceTravel;
		m_sliceTravel += kSliceCycleSpeed * dt;
		if (previous < m_resizeSliceCenter && m_sliceTravel >= m_resizeSliceCenter) {
			m_sliceTravel = m_resizeSliceCenter;
			next(m_nextPreset.boxSize > m_activePreset.boxSize ? Phase::ExpandPlane : Phase::ShrinkGrid);
		}
		break;
	}
	case Phase::ExpandPlane:
		if (animate(m_visualPlaneSize)) next(Phase::ExpandGrid);
		break;
	case Phase::ExpandGrid:
		if (animate(m_visualGridSize)) completeBoxResize(services);
		break;
	case Phase::ShrinkGrid:
		if (animate(m_visualGridSize)) next(Phase::ShrinkPlane);
		break;
	case Phase::ShrinkPlane:
		if (animate(m_visualPlaneSize)) {
			next(Phase::ShrinkBoundary);
			moveCamera();
		}
		break;
	case Phase::ShrinkBoundary:
		if (changesResolution) {
			const float t = std::clamp(m_resizePhaseElapsed / kResizeStageDuration, 0.0f, 1.0f);
			m_visualPlanePosition = mix(m_activePreset.boxSize * 0.5f, m_nextPreset.boxSize * 0.5f,
				t * t * (3.0f - 2.0f * t));
		}
		if (animate(m_visualBoundarySize)) completeBoxResize(services);
		break;
	case Phase::Idle:
		break;
	}
}

void DiagnosticIdle::completeBoxResize(WorkspaceServices& services) {
	// This is a display-space commit. Never reallocate particles or mesh voxels.
	m_activePreset = m_nextPreset;
	services.renderer->setWorkspaceGrid(m_activePreset);
	if (m_activePreset.boxSize == m_requestedPreset.boxSize)
		m_boxResizePhase = BoxResizePhase::Idle;
	else
		startNextResizeStep();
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
	m_visualTransition = VisualTransitionState::Grid3D_ReleaseSlice;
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

void DiagnosticIdle::endIlluminationEdit(WorkspaceServices& services) {
	m_lightStage = LightStage::Off;
	if (services.camera) services.camera->setIlluminationInspection(false);
}

void DiagnosticIdle::editIllumination(WorkspaceInputAction action, WorkspaceServices& services) {
	using Action = WorkspaceInputAction;
	switch (action) {
	case Action::Decrease:
	case Action::Increase:
		// View yaw never changes the light. Idle resumes from this exact view.
		m_previewRotationDegrees = std::fmod(m_previewRotationDegrees +
			(action == Action::Increase ? 3.0f : -3.0f) + 360.0f, 360.0f);
		break;
	case Action::Previous:
	case Action::Next: {
		int& angle = m_lightStage == LightStage::TiltRing ?
			m_lightDraft.tiltDeg : m_lightDraft.angleDeg;
		angle = vitru::GlobalIllumination::wrap(angle + (action == Action::Previous ? 1 : -1));
		break;
	}
	case Action::Activate:
		if (m_lightStage == LightStage::TiltRing) {
			m_lightStage = LightStage::PlaceLight;
		}
		else {
			m_illumination = m_lightDraft;
			if (services.renderer) services.renderer->setGlobalIllumination(m_illumination);
			endIlluminationEdit(services);
		}
		break;
	case Action::Back:
		if (m_lightStage == LightStage::PlaceLight)
			m_lightStage = LightStage::TiltRing;
		else
			endIlluminationEdit(services);
		break;
	default:
		break;
	}
}

bool DiagnosticIdle::allowsInputRepeat(const WorkspaceInputEvent& input) const {
	using Action = WorkspaceInputAction;
	return illuminationEditing() && (input.action == Action::Decrease ||
		input.action == Action::Increase || input.action == Action::Previous || input.action == Action::Next);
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
		m_requestedPreset = vitru::cycleBoxPreset(m_requestedPreset, direction);
		break;

	case GlobalShellRow::GlobalIllumination: // E enters the two-stage editor.
	case GlobalShellRow::Configure:
		break;
	}
}
