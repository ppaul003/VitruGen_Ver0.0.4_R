#ifndef CAMERA_PROCESS_H
#define CAMERA_PROCESS_H

#include <GL/glew.h>
#include <cmath>

class CameraProcessor {
public:
	enum CameraBehaviorMode {
		CAM_MENU_PREVIEW = 0,

		CAM_STANDARD_3D_ORBIT,
		CAM_STANDARD_2D_LOCKED,
		CAM_STANDARD_OBJECT_ORBIT,
		CAM_STANDARD_OBJECT_SELECTION_LOCKED,

		// SINGLE_PARTICLE OpenGL / particle-anchor workspace.
		CAM_SINGLE_PARTICLE_ORBIT_CLOSE,

		// SINGLE_PARTICLE sub-layer 1: XY workplane selection.
		CAM_SINGLE_PARTICLE_WORKPLANE_LOCKED,

		// SINGLE_PARTICLE sub-layer 2: volume render.
		CAM_SINGLE_PARTICLE_VOLUME,

		// SINGLE_PARTICLE sub-layer 3: marching cubes.
		CAM_SINGLE_PARTICLE_MARCHING_CUBES
	};

	CameraProcessor();
	~CameraProcessor();

	void zoom(float amount);

	void orbit(float dx, float dy);

	void updateLag();
	void applyMenuCameraTransform();
	void applyViewCameraTransform();

	float* getTranslation() { return m_camera_trans; };
	float* getRotation() { return m_camera_rot; };
	float* getLaggedTranslation() { return m_camera_trans_lag; };
	float* getLaggedRotation() { return m_camera_rot_lag; };
	const float* getLaggedRotation() const { return m_camera_rot_lag; };

	// --- CAMERA TRANSFORMS ---
	static void xform(float* v, float* r, GLfloat* m);
	static void ixform(float* v, float* r, GLfloat* m);
	static void ixformPoint(float* v, float* r, GLfloat* m);

	void focus3DFromMenu(float previewRotationDegrees);
	void focusStandard3DView();
	void focusStandard2DView();
	void focusStandardObjectView();
	void focusSingleParticleConfigView();

	void setBehaviorMode(CameraBehaviorMode mode);
	CameraBehaviorMode getBehaviorMode() const { return m_behaviorMode; }

	bool orbitEnabled() const;
	bool isSingleParticleCamera() const;
	bool isObjectPreviewCamera() const;
	bool isWorkplaneLocked() const;
	float getOrbitSensitivityScale() const;

	void setIlluminationInspection(bool active);
	void updateBehavior();
	void setTargetStandard3D();
	void setTargetStandard2D();
	void setTargetStandardObject();
	void setTargetSingleParticleClose();
	void setTargetSingleParticleWorkplaneLocked();
	void setTargetVolumeRender();
	void setTargetMarchingCubes();

	void zoomByWheel(int wheelButton);

	// --- SINGLE_PARTICLE pocket / volume zoom distances ---
	void updatePocketZoomLag();

	float getParticleWorkspaceZs() const { return m_particleWorkspaceZs; }
	float getObjectPreviewZs() const { return m_objectPreviewZs; }
	float getVolumeRenderZs() const { return m_volumeRenderZs; }

	void zoomParticleWorkspaceByWheel(int wheelButton);
	void zoomObjectPreviewByWheel(int wheelButton);
	void zoomVolumeRenderByWheel(int wheelButton);

	void resetParticleWorkspaceZoom();
	void resetObjectPreviewZoom();
	void resetVolumeRenderZoom();
	void resetPocketZooms();

	float adaptivePocketZoomStep(
		float currentZs,
		float minZs,
		float dampingStartZs,
		float baseStep,
		float minStep
	) const;

	// Absolute framing relative to the default model box. Pocket cameras stay independent.
	void beginWorkspaceResize(float scale, float duration);
	void beginTransitionToCentered2D(float duration = 0.45f);
	void beginTransitionToStandard2D(float duration = 0.35f);
	void beginTransitionToPreMenu2D(float duration = 0.45f);

	void beginTransitionToStandard3D(float duration = 1.25f);

	void beginTransitionToStandardObject(float duration = 1.25f);
	void beginTransitionToMenu(float duration = 1.25f);
	void updatePoseTransition(float deltaTime);
	bool poseTransitionActive() const { return m_poseTransitionActive; }

	
	
	

private:
	void beginTransitionToPose(
		float tx, float ty, float tz,
		float rx, float ry, float rz,
		float duration);

	// --- SINGLE_PARTICLE local pocket camera distances ---
	static constexpr float kPocketZoomInertia = 0.10f;

	static constexpr float kParticleWorkspaceZsDefault = 256.0f;
	//static constexpr float kParticleWorkspaceZsDefault = 80.0f;
	// `particleWorkspaceZs` is converted by EuclidRenderer into an OpenGL
	// camera distance. With the current renderer mapping:
	//      distance ~= 4.0f * (zs / 256.0f)
	// so zs=128 enters the 4x4 workspace cube, and zs=48 gives a close but
	// still safe inspection distance around the particle/mesh anchor.
	static constexpr float kParticleWorkspaceZsMin = 32.0f;
	static constexpr float kParticleWorkspaceZsMax = 1024.0f;

	static constexpr float kVolumeRenderZsDefault = 256.0f;
	static constexpr float kVolumeRenderZsMin = 1.0f;
	static constexpr float kVolumeRenderZsMax = 1024.0f;

	static constexpr float kPocketZoomBaseStep = 7.0f;
	static constexpr float kPocketZoomMinStep = 0.35f;

	static constexpr float kParticleWorkspaceDampingStartZs = 128.0f;

	// Generic close-object pocket used by mesh-preview workspaces. Keeping
	// this distance separate prevents TextureMap camera changes from altering
	// SINGLE_PARTICLE's remembered zoom.
	static constexpr float kObjectPreviewZsDefault = 48.0f;
	static constexpr float kObjectPreviewZsMin = 32.0f;
	static constexpr float kObjectPreviewZsMax = 192.0f;
	static constexpr float kObjectPreviewDampingStartZs = 128.0f;

	static constexpr float kVolumeRenderDampingStartZs = 128.0f;

	static constexpr float kSingleParticleOrbitMinScale = 0.22f;
	static constexpr float kInertia = 0.1f;

	float m_workspaceScale = 1.0f;
	bool m_illuminationInspection = false;
	CameraBehaviorMode m_behaviorMode = CAM_MENU_PREVIEW;

	bool m_poseTransitionActive = false;

	float m_poseTransitionElapsed = 0.0f;
	float m_poseTransitionDuration = 1.25f;

	float m_poseStartTrans[3];
	float m_poseStartRot[3];

	float m_poseTargetTrans[3];
	float m_poseTargetRot[3];

	float m_camera_trans[3];
	float m_camera_rot[3];

	float m_camera_trans_lag[3];
	float m_camera_rot_lag[3];

	float m_menuCubeRotation;

	float m_minZoomZ = -1.25f;
	float m_maxZoomZ = -12.0f;
	float m_bumpT = 0.0f;

	float m_particleWorkspaceZs =
		kParticleWorkspaceZsDefault;

	float m_particleWorkspaceZsTarget =
		kParticleWorkspaceZsDefault;

	float m_objectPreviewZs =
		kObjectPreviewZsDefault;

	float m_objectPreviewZsTarget =
		kObjectPreviewZsDefault;

	float m_volumeRenderZs =
		kVolumeRenderZsDefault;

	float m_volumeRenderZsTarget =
		kVolumeRenderZsDefault;
};

#endif
