#ifndef DIAGNOSTICS_IDLE_H
#define DIAGNOSTICS_IDLE_H

#include "IWorkspace.h"
#include "WorkspaceGrid.h"
#include "GlobalIllumination.h"

#include <cstddef>
#include <vector>

class TheArbiter;

class DiagnosticIdle :
	public IWorkspace {

public:
	enum class BoxResizePhase {
		Idle, SetHold, ExpandBoundary, WaitForExpandSliceCenter,
		ExpandPlane, ExpandGrid, WaitForShrinkSliceCenter,
		ShrinkGrid, ShrinkPlane, ShrinkBoundary,
		WaitForExpandSliceStart, ExpandPlaneSweep, RepositionOuterSlice,
		RevealOuterGrid, WaitForShrinkSliceStart, ShrinkPlaneSweep
	};

	bool boxResizeActive() const { return m_boxResizePhase != BoxResizePhase::Idle; }
	BoxResizePhase boxResizePhase() const { return m_boxResizePhase; }

	enum class VisualTransitionState {
		Idle = 0,

		Grid3D_OrientToFront,
		Grid3D_CaptureSlice,
		Grid3D_HoldCenter,

		Grid3D_ReleaseSlice,

		Grid2D_OrientToFront,
		Grid2D_WaitForXYStart,
		Grid2D_SweepToFront,
		Grid2D_HoldFront,
		Grid2D_ReturnSweep
	};

public:
	bool initialize(WorkspaceServices& services) override;

	void enter(WorkspaceServices& services) override;
	void exit(WorkspaceServices& services) override;

	void update(
		const WorkspaceFrameContext& frame,
		WorkspaceServices& services
	) override;

	void render(
		const WorkspaceFrameContext& frame,
		WorkspaceServices& services
	) override;

	bool handleInput(
		const WorkspaceInputEvent& input,
		WorkspaceServices& services
	) override;

	WorkspacePresentation
		buildPresentation() const override;

	void beginGrid3DEnterTransition();
	void beginGrid3DReturnTransition();
	void beginGrid2DEnterTransition();
	void beginGrid2DReturnTransition();

	bool grid3DEnterVisualComplete() const { return m_grid3DEnterComplete; }
	bool grid3DReturnVisualComplete() const { return m_grid3DReturnComplete; }
	bool grid2DEnterVisualComplete() const { return m_grid2DEnterComplete; }
	bool grid2DReturnVisualComplete() const { return m_grid2DReturnComplete; }

	bool illuminationEditing() const { return m_lightStage != LightStage::Off; }
	bool allowsInputRepeat(const WorkspaceInputEvent& input) const override;

	float previewRotationDegrees() const { return m_previewRotationDegrees; }

private:
	enum class GlobalShellRow {
		Domain,
		SimulationBox,
		GlobalIllumination,
		Configure
	};

	bool idleSelected() const;
	const char* selectedEnvironmentName() const;
	const std::vector<GlobalShellRow>& globalShellRows() const;
	GlobalShellRow selectedShellRow() const;
	void cycleEnvironment(int direction);
	void moveGlobalShellCursor(int direciton);
	void adjustGlobalShellValue(int direciton);

	void startNextResizeStep();
	void updateBoxResize(float dt, WorkspaceServices& services);
	void completeBoxResize(WorkspaceServices& services);
	void waitForSliceCenter(BoxResizePhase phase);
	void waitForSliceStart(BoxResizePhase phase);

private:
	static constexpr float kPreviewRotationSpeed = 25.0f;
	static constexpr float kSliceCycleSpeed = 0.35f;

	// ---------------------------------------------------------
	// DOMAIN TRANSITION SPEEDS
	//
	// Faster than normal Layer-0 idle motion so AUTO:
	// transition visually reads as deliberate system control.
	// ---------------------------------------------------------
	static constexpr float kTransitionRotationSpeed = 120.0f;
	static constexpr float kTransitionSliceSpeed = 1.40f;

	std::size_t m_shellCursor = 0;

	TheArbiter* m_arbiter = nullptr;

	VisualTransitionState m_visualTransition =
		VisualTransitionState::Idle;

	bool m_grid3DEnterComplete = false;
	bool m_grid3DReturnComplete = false;
	bool m_grid2DEnterComplete = false;
	bool m_grid2DReturnComplete = false;

	// Only a completed step publishes a new model grid to the renderer.
	vitru::WorkspaceGrid m_activePreset = vitru::kWorkspaceGrid;
	vitru::WorkspaceGrid m_requestedPreset = vitru::kWorkspaceGrid;
	vitru::WorkspaceGrid m_nextPreset = vitru::kWorkspaceGrid;
	BoxResizePhase m_boxResizePhase = BoxResizePhase::Idle;
	static constexpr float kResizeHoldDuration = 0.20f;
	static constexpr float kResizeStageDuration = 0.50f;
	static constexpr float kResizeSweepDuration = 1.50f;
	static constexpr float kSliceRepositionDuration = 0.25f;

	int m_visualGridDim = vitru::kWorkspaceGrid.dimension;
	float m_visualBoundarySize = static_cast<float>(vitru::kWorkspaceGrid.boxSize);
	float m_visualGridSize = static_cast<float>(vitru::kWorkspaceGrid.boxSize);
	float m_visualPlaneSize = static_cast<float>(vitru::kWorkspaceGrid.boxSize);
	float m_visualInnerSize = static_cast<float>(vitru::kWorkspaceGrid.boxSize);
	float m_visualPlanePosition = 0.0f;
	float m_resizeSliceStart = 0.0f;
	float m_resizeSliceCenter = 0.5f;
	float m_sweepProgress = 0.0f;
	float m_resizePhaseElapsed = 0.0f;

	enum class LightStage { Off, TiltRing, PlaceLight };
	LightStage m_lightStage = LightStage::Off;
	vitru::GlobalIllumination m_illumination;
	vitru::GlobalIllumination m_lightDraft;
	void editIllumination(WorkspaceInputAction action, WorkspaceServices& services);
	void endIlluminationEdit(WorkspaceServices& services);

	float m_previewRotationDegrees = 0.0f;

	// Unwrapped rather than fmod'd.
	// This makes "wait for NEXT pass" easy to calculate.
	float m_sliceTravel = 0.0f;

	float m_targetRotationDegrees = 0.0f;
	float m_targetSliceTravel = 0.0f;
	float m_grid2DPlaneProgress = 0.0f;

};

#endif
