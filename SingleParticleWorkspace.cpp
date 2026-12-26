#include "SingleParticleWorkspace.h"

#include <GL/glew.h>
#include <GL/freeglut.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "Camera.h"
#include "ViewPort.h"
#include "TheArbiter.h"
#include "kernel.h"
#include "marchingCubes.h"
#include "particleSystem.h"
#include "renderer_Euclid.h"
#include "ProjectAssetRepository.h"

using namespace std;
using namespace glm;

namespace {
	template <typename Enum>
	Enum cycleEnum(Enum current, int count, int direction) {
		if (count <= 0 || direction == 0) return current;
		const int value = static_cast<int>(current);
		const int step = direction < 0 ? -1 : 1;
		return static_cast<Enum>((value + step + count) % count);
	}

	WorkspacePanelRow makeRow(
		const std::string& label,
		const std::string& value,
		bool selected,
		bool subordinate = false) {

		WorkspacePanelRow row;
		row.label = label;
		row.value = value;
		row.selectable = true;
		row.selected = selected;
		row.subordinate = subordinate;
		return row;
	}

	WorkspacePanelRow makeInfoRow(
		const std::string& label,
		const std::string& value = std::string(),
		WorkspaceStatusTone tone = WorkspaceStatusTone::Neutral) {
		WorkspacePanelRow row;
		row.label = label;
		row.value = value;
		row.tone = tone;
		return row;
	}

	struct InjectionDirection { int x; int y; int z; };
	constexpr int kSubLinkRotationSteps[] = { 1, 20, 45, 90, 180 };
	constexpr int kSubLinkRotationStepCount = 5;
	constexpr InjectionDirection kInjectionDirections[] = {
		{ 0, 0, 0 },
		{ 1, 0, 0 }, { 0, 1, 0 }, { -1, 0, 0 },
		{ 0, 0, 1 }, { 0, -1, 0 }, { 0, 0, -1 },
		{ 0, 1, -1 }, { 1, 1, 0 }, { 0, 1, 1 },
		{ -1, 1, 0 }, { 1, -1, 0 }, { 0, -1, -1 },
		{ -1, -1, 0 }, { 0, -1, 1 }, { -1, 0, -1 },
		{ 1, 0, -1 }, { -1, 0, 1 }, { 1, 0, 1 },
		{ 1, -1, 1 }, { -1, 1, -1 }, { 1, 1, -1 },
		{ -1, -1, 1 }, { 1, -1, -1 }, { -1, 1, 1 },
		{ 1, 1, 1 }, { -1, -1, -1 }
	};

	enum WorkspaceMenuCommand {
		MenuPrimary = 1,
		MenuTogglePanel,
		MenuBack,
		MenuLoad,
		MenuSave,
		MenuSaveAs,
		MenuExportObj,
		MenuToReference,
		MenuToShape,
		MenuToVolume,
		MenuToPreview,
		MenuToEdit,
		MenuToOffset,
		MenuToApply,
		MenuRunMarchingCubes,
		MenuCommit,
		MenuCollisionBase = 100,
		MenuRenderSourceBase = 120,
		MenuMeshBoundBase = 130,
		MenuDisplayBase = 140,
		MenuCageBase = 150,
		MenuPrimitiveBase = 200,
		MenuScaleModeBase = 220,
		MenuRotationModeBase = 230,
		MenuResetScale = 240,
		MenuResetRotation,
		MenuOffsetAxisBase = 250,
		MenuResetOffset = 260,
		MenuToggleInjectionMode,
		MenuCommitBrushBase,
		MenuMirrorBase = 270,
		MenuSubLinkSlotBase = 280, // 280..283: LINK_00..LINK_03
		MenuToSubLink = 284,
		MenuCreateSubLink,
		MenuDeleteSubLink,
		MenuEditSubLink,
		MenuSubLinkJointTypeBase = 290, // 290..292: REVOLUTE, SLIDE, NONE
		MenuSubLinkConfigureMesh = 293,
		MenuSubLinkPreview,
		MenuSubLinkScaleWhole,
		MenuSubLinkResetScale,
		MenuSubLinkPitch,
		MenuSubLinkYaw,
		MenuSubLinkRoll,
		MenuSubLinkResetRotation,
		MenuSubLinkConfigureJoint,
		MenuSubLinkJointOffset,
		MenuSubLinkCommitJoint,
		MenuSubLinkOpenEmitters,
		MenuSubLinkReturnJoint,
		MenuSubLinkReturnMesh,
		MenuSubLinkReturnPreview,
		MenuSubLinkEditPitchLimit,
		MenuSubLinkEditYawLimit,
		MenuSubLinkEditRollLimit,
		MenuSubLinkEditSlideLimit,
		MenuSubLinkEmitterSlotBase = 320,
		MenuSubLinkCreateEmitter = 324,
		MenuSubLinkDeleteEmitter,
		MenuSubLinkEmitterTypeBase = 330,
		MenuSubLinkEmitterEditOffset = 334,
		MenuSubLinkEmitterEditDirection,
		MenuSubLinkFinalPreview = 340,
		MenuSubLinkBackToRender,
		MenuSubLinkPreviewAxisBase = 344, // 344..346: pitch/slide, yaw, roll
		MenuSubLinkPreviewReset = 347,
		MenuSubLinkPreviewResetAll,
		MenuSubLinkPreviewGuides,
		MenuSubLinkBackToEdit
	};
}

struct SingleParticleWorkspace::ReferenceModel {
	EuclidRenderer::ParticleMesh mesh;
	std::string name;
	std::shared_ptr<const vitru::StaticParticleAsset> cpuAsset; // attachment geometry/materials for VSPA
};

void SingleParticleWorkspace::resetComparison() {
	m_compareStage = CompareStage::Idle;
	m_candidate = {};
	m_reference = {};
	if (m_pendingHostRequest == HostRequest::LoadReference)
		m_pendingHostRequest = HostRequest::None;
}

const SingleParticleWorkspace::Comparison& SingleParticleWorkspace::comparison() const {
	return (m_compareStage == CompareStage::Idle || m_compareStage == CompareStage::ChooseAction)
		? m_reference : m_candidate;
}

bool SingleParticleWorkspace::referenceControlsActive() const {
	return m_subLayer == SubLayer::VolumeRender && m_assemblyNode == AssemblyNode::Preview &&
		(m_compareStage != CompareStage::Idle ||
			(m_subLayerPanelOpen && m_activePanelItem == PREVIEW_LIST_REFERENCE));
}

bool SingleParticleWorkspace::showingReference() const {
	return m_subLayer == SubLayer::VolumeRender && m_assemblyNode == AssemblyNode::Preview &&
		m_compareStage != CompareStage::Voxel && m_compareStage != CompareStage::Picker &&
		comparison().model != nullptr;
}

bool SingleParticleWorkspace::allowsInputRepeat(const WorkspaceInputEvent& input) const {
	if (subLinkPreviewActive() && (input.action == WorkspaceInputAction::Decrease ||
		input.action == WorkspaceInputAction::Increase)) {
		const int row = m_subLayerPanelOpen ? m_activePanelItem : m_subLinkPreviewMotionRow;
		return row >= 1 && row <= 3 && subLinkPreviewRowAvailable(row);
	}
	return (m_compareStage == CompareStage::Scale || m_compareStage == CompareStage::Distance) &&
		(input.action == WorkspaceInputAction::Previous || input.action == WorkspaceInputAction::Next);
}

bool SingleParticleWorkspace::finishReferencePick(const vitru::StaticParticleAsset* asset) {
	if (m_compareStage != CompareStage::Picker || !referenceControlsActive()) return false;
	if (!asset) {
		m_compareStage = CompareStage::Voxel;
		return true;
	}
	auto model = std::make_shared<ReferenceModel>();
	if (!m_renderer || !m_renderer->uploadStaticMesh(*asset, model->mesh)) return false;
	model->name = asset->name;
	m_candidate.model = std::move(model);
	m_compareStage = CompareStage::Preview;
	return true;
}

bool SingleParticleWorkspace::finishSubLinkMeshPick(const vitru::StaticParticleAsset& asset) {
	if (m_subLayer != SubLayer::SubLinkEdit || m_subLinkNode != SubLinkNode::MeshAttachment)
		return false;
	auto& slot = m_subLinkSlots[m_selectedSubLink];
	if (!slot.enabled || !m_renderer) return false;
	auto model = std::make_shared<ReferenceModel>();
	// Only replace the selected attachment after a successful GL upload.
	if (!m_renderer->uploadStaticMesh(asset, model->mesh)) return false;
	model->name = asset.name;
	// Hold the canonical CPU mesh instead of trying to read GPU VBOs back on save.
	auto cpu = std::make_shared<vitru::StaticParticleAsset>(asset);
	cpu->id = vitru::INVALID_ASSET_ID;
	cpu->schemaVersion = 1u;
	cpu->subLinks.clear();
	cpu->volumetricSource = {};
	model->cpuAsset = std::move(cpu);
	slot.attachmentMesh = std::move(model);
	slot.jointCommitted = false;
	return true;
}

vitru::SubLinkDefinition SingleParticleWorkspace::subLinkDefinition(int index) const {
	const auto& slot = m_subLinkSlots[index];
	const auto vec = [](const float3& p) { return vitru::Vec3{ p.x, p.y, p.z }; };
	vitru::SubLinkDefinition link;
	link.slotIndex = static_cast<std::uint32_t>(index);
	link.jointType = slot.jointType;
	link.jointOffset = vec(slot.jointOffset);
	link.meshOffset = vec(slot.meshOffset);
	link.meshRotationDegrees = vec(slot.meshRotationDeg);
	link.meshScale = slot.meshScale;
	link.axisLimits = slot.axisLimits;
	link.slideMin = slot.slideMin;
	link.slideMax = slot.slideMax;
	link.jointCommitted = slot.jointCommitted;
	link.emitters = slot.emitters;
	if (slot.attachmentMesh) link.attachment = slot.attachmentMesh->cpuAsset;
	return link;
}

bool SingleParticleWorkspace::captureSubLinkAssembly(vitru::StaticParticleAsset& asset) const {
	// Do not turn an untouched legacy base into an assembly simply because the
	// editor's first placeholder slot is enabled by default.
	if (!m_subLinkAuthoringStarted) return true;
	std::vector<vitru::SubLinkDefinition> links;
	for (int i = 0; i < kSubLinkSlotCount; ++i) {
		const auto& slot = m_subLinkSlots[i];
		if (!slot.enabled) continue;
		if (slot.attachmentMesh && !slot.attachmentMesh->cpuAsset) return false;
		links.push_back(subLinkDefinition(i));
	}
	asset.subLinks = std::move(links);
	asset.schemaVersion = vitru::kStaticParticleSchemaVersion;
	asset.collision.radius = m_particleRadius;
	asset.anchor.collision = asset.collision;
	return asset.validateSubLinks();
}

bool SingleParticleWorkspace::restoreSubLinkAssembly(const vitru::StaticParticleAsset& asset) {
	if (asset.schemaVersion == 1u && asset.subLinks.empty()) {
		resetSubLinkSlots();
		return true;
	}
	if (!asset.validateSubLinks() || !m_renderer || !std::isfinite(asset.collision.radius) ||
		asset.collision.radius <= 0.0f) return false;
	// Upload into temporary slots before replacing the editor's current links.
	std::array<SubLinkSlot, kSubLinkSlotCount> restored{};
	const auto vec = [](const vitru::Vec3& p) { return make_float3(p.x, p.y, p.z); };
	for (const auto& link : asset.subLinks) {
		auto& slot = restored[link.slotIndex];
		slot.enabled = true;
		slot.jointType = link.jointType;
		slot.jointOffset = vec(link.jointOffset);
		slot.meshOffset = vec(link.meshOffset);
		slot.meshRotationDeg = vec(link.meshRotationDegrees);
		slot.meshScale = link.meshScale;
		slot.axisLimits = link.axisLimits;
		slot.slideMin = link.slideMin;
		slot.slideMax = link.slideMax;
		slot.jointCommitted = link.jointCommitted;
		slot.emitters = link.emitters;
		if (link.attachment) {
			auto model = std::make_shared<ReferenceModel>();
			if (!m_renderer->uploadStaticMesh(*link.attachment, model->mesh)) return false;
			model->name = link.attachment->name;
			model->cpuAsset = link.attachment;
			slot.attachmentMesh = std::move(model);
		}
	}
	m_subLinkSlots = std::move(restored);
	m_subLinkPreviewPoses = {};
	m_subLinkAuthoringStarted = true;
	m_subLinkNode = SubLinkNode::Preview;
	m_subLinkEmitterPanel = false;
	m_subLinkLimitField = 0;
	m_selectedSubLink = 0;
	// Use the first enabled stable slot, including sparse assemblies.
	for (int i = 0; i < kSubLinkSlotCount; ++i) if (m_subLinkSlots[i].enabled) {
		m_selectedSubLink = i;
		break;
	}
	// A single restored sphere remains authoritative for all attachment meshes.
	m_particleRadius = asset.collision.radius;
	if (m_anchorPlaced) {
		placeAnchor();
		if (m_services) syncParticleRendering(*m_services);
	}
	return true;
}

void SingleParticleWorkspace::handleComparison(WorkspaceInputAction action) {
	using Action = WorkspaceInputAction;
	const bool back = action == Action::Back;
	const bool accept = action == Action::Activate;
	const int step = action == Action::Previous ? 1 : action == Action::Next ? -1 : 0;
	const auto openPicker = [this]() {
		m_candidate.model.reset();
		m_compareStage = CompareStage::Picker;
		m_pendingHostRequest = HostRequest::LoadReference;
	};

	switch (m_compareStage) {
	case CompareStage::Idle:
		m_clearReferenceSelected = false;
		m_compareStage = CompareStage::ChooseAction;
		break;
	case CompareStage::ChooseAction:
		if (back) m_compareStage = CompareStage::Idle;
		else if (action == Action::Decrease || action == Action::Increase)
			m_clearReferenceSelected = !m_clearReferenceSelected;
		else if (accept) {
			if (m_clearReferenceSelected) {
				resetComparison();
				break;
			}
			// Keep the confirmed reference only for rollback. Start a fresh placement.
			m_candidate = {};
			m_candidate.voxel = hasInjectionVoxelSelected() ? m_injectionVoxel : InjectionVoxel::Voxel121;
			m_compareStage = CompareStage::Voxel;
		}
		break;
	case CompareStage::Voxel:
		if (back) {
			m_candidate = {};
			m_compareStage = CompareStage::ChooseAction;
		}
		else if (accept) openPicker();
		else if (action == Action::Decrease || action == Action::Increase) {
			// CLEAR has its own action. Only cycle through usable directions here.
			do {
				m_candidate.voxel = cycleEnum(m_candidate.voxel, static_cast<int>(InjectionVoxel::Count),
					action == Action::Increase ? 1 : -1);
			} while (m_candidate.voxel == InjectionVoxel::None);
		}
		break;
	case CompareStage::Picker:
		break; // The host owns input until finishReferencePick.
	case CompareStage::Preview:
		if (back) openPicker();
		else if (action == Action::Toggle) {
			m_beforeAdjustment = m_candidate.workingScale;
			m_compareStage = CompareStage::Scale;
			m_subLayerPanelOpen = false;
		}
		else if (accept) {
			m_beforeAdjustment = m_candidate.rail;
			m_compareStage = CompareStage::Distance;
		}
		break;
	case CompareStage::Scale:
		if (step) {
			const int ticks = static_cast<int>(std::round(m_candidate.workingScale * 20)) + step;
			m_candidate.workingScale = std::clamp(ticks, 2, 80) / 20.0f;
		}
		else if (back || action == Action::Toggle || accept) {
			if (back) m_candidate.workingScale = m_beforeAdjustment;
			m_subLayerPanelOpen = true;
			m_compareStage = CompareStage::Preview;
		}
		break;
	case CompareStage::Distance:
		if (step) {
			const int ticks = static_cast<int>(std::round(m_candidate.rail * 100)) + step;
			m_candidate.rail = std::clamp(ticks, 0, 100) / 100.0f;
		}
		else if (back) {
			m_candidate.rail = m_beforeAdjustment;
			m_compareStage = CompareStage::Preview;
		}
		else if (accept) {
			m_reference = std::move(m_candidate);
			m_candidate = {};
			m_compareStage = CompareStage::Idle;
		}
		break;
	}
}

void SingleParticleWorkspace::drawReference(const WorkspaceFrameContext& frame) {
	const auto& current = comparison();
	const auto& direction = kInjectionDirections[static_cast<int>(current.voxel)];
	const glm::vec3 railEnd(direction.x * m_volumeSize.x,
		direction.y * m_volumeSize.y, direction.z * m_volumeSize.z);
	m_renderer->displayVolumeReference(current.model->mesh, frame.thetaRad, frame.phiRad,
		frame.volumeRenderZs, railEnd * (1.0f - current.rail), railEnd,
		m_compareStage == CompareStage::Distance);
}

SingleParticleWorkspace::SingleParticleWorkspace() = default;
SingleParticleWorkspace::~SingleParticleWorkspace() {
	releaseCadResources();
}

void SingleParticleWorkspace::shutdown() {
	resetComparison();
	resetSubLinkSlots(); // release attachment GL resources before context shutdown
	releaseCadResources();
	m_particleSystem.reset();
	m_singleParticleSystem = nullptr;
	m_singleParticleRadii = nullptr;
	m_renderer = nullptr;
	m_services = nullptr;
	m_entered = false;
	m_initialized = false;
}

void SingleParticleWorkspace::activateLoadedStaticParticleBase(
	bool editableVolumeRestored) {
	resetComparison();
	resetSubLinkSlots();
	m_authoringSource = AuthoringSource::LoadedStaticMesh;
	m_loadedStaticMeshHasEditableVolume = editableVolumeRestored;
	m_nativeBaseEdited = false;
	// A mesh-only load must not inherit the previous particle's committed SDF.
	if (!editableVolumeRestored) {
		m_hasCommittedGeometry = false;
		m_committedVolumeReady = false;
	}
	m_particleRenderMode = ParticleRenderMode::Mesh;
	resetVolumeState(m_volume0State, VOLUME_PRIMITIVE_BASE);
	resetVolumeState(m_volume1State, VOLUME_PRIMITIVE_SPHERE);
	m_assemblyNode = AssemblyNode::Preview;
	m_injectionVoxel = InjectionVoxel::None;
	m_editTarget = EditTarget::Volume0;
	m_injectionMode = InjectionMode::Fuse;
	m_mirrorMode = MirrorMode::None;
	m_objectEditMode = ObjectEditMode::ScaleWhole;
	m_objectRotationMode = ObjectRotationMode::Pitch;
	m_objectTransformMode = ObjectTransformMode::Scale;
	m_offsetVector = OffsetVector::X;
	m_injectionRailT = 0.0f;
	markVolumeDirty();
}

bool SingleParticleWorkspace::initialize(WorkspaceServices& services) {
	if (m_initialized) return true;
	if (!services.renderer || !services.arbiter) return false;

	const uint3 grid = make_uint3(1u, 1u, 1u);
	m_particleRadii.assign(1u, m_particleRadius);
	m_particleSystem = std::make_unique<ParticleSystem>(1u, grid, true);
	m_singleParticleSystem = m_particleSystem.get();
	m_singleParticleRadii = &m_particleRadii;
	m_renderer = services.renderer;
	m_particleSystem->setUniformParticleColor(1.0f, 0.0f, 0.0f, 1.0f);
	m_particleSystem->reset(ParticleSystem::CNFG_DEFAULT_RESTART);

	if (!initializeCadResources()) {
		std::printf(
			"[SingleParticleWorkspace] WARNING: CAD resources are unavailable.\n");
	}

	m_services = &services;
	m_initialized = true;
	return true;
}

void SingleParticleWorkspace::enter(WorkspaceServices& services) {
	m_services = &services;
	m_entered = true;

	if (services.arbiter) {
		services.arbiter->setWorkspaceDomain(TheArbiter::WorkspaceDomain::GRID_3D);
		services.arbiter->setActiveWorkspace(
			TheArbiter::WorkspaceId::SINGLE_PARTICLE_MCAD);
	}

	updateCameraIntent(services);
	syncParticleRendering(services);
}

void SingleParticleWorkspace::exit(WorkspaceServices& services) {
	resetComparison();
	m_entered = false;
	if (services.renderer) services.renderer->setParticleHighlighted(false);
}

void SingleParticleWorkspace::update(
	const WorkspaceFrameContext& frame,
	WorkspaceServices& services) {

	m_lastFrame = frame;
	if (m_anchorPlaced) syncParticleRendering(services);
}

void SingleParticleWorkspace::render(
	const WorkspaceFrameContext& frame, 
	WorkspaceServices& services) {

	if (!services.renderer || !frame.displayEnabled) return;

	EuclidRenderer& renderer = *services.renderer;
	
	const bool layer1 = services.arbiter &&
		services.arbiter->isDomainSelection();

	const bool layer2 = services.arbiter &&
		services.arbiter->isWorkspaceConfiguration();

	const bool referenceOrShape = services.arbiter &&
		services.arbiter->isActiveWorkspace() &&
		(m_subLayer == SubLayer::Reference || m_subLayer == SubLayer::ShapeEdit ||
		 m_subLayer == SubLayer::SubLinkEdit || subLinkPreviewActive());

	// ---------------------------------------------------------
	// LAYER 1
	//
	// GOLD displays the complete GRID_3D domain before the
	// SINGLE_PARTICLE anchor workspace becomes active.
	// ---------------------------------------------------------
	if (layer1) {
		renderer.displayWorkspaceGrid3D();

		return;
	}

	if (services.arbiter && services.arbiter->isActiveWorkspace() &&
		(m_subLayer == SubLayer::VolumeRender ||
			m_subLayer == SubLayer::MarchingCubes)) {

		// Keep the color quad, depth plane, reference and guides in one viewport.
		// Pull the comparison camera back without changing either model's units
		// or the user's zoom in the editing and marching cubes workspaces.
		const bool comparing = showingReference() || m_compareStage == CompareStage::Voxel;
		WorkspaceFrameContext view = frame;
		glPushAttrib(GL_VIEWPORT_BIT);
		if (comparing) {
			view.volumeRenderZs *= 1.55f;
			const int panel = services.viewport ? services.viewport->subLayerPanelExtent() : 0;
			const int shiftX = (std::min)(panel / 2, frame.viewportWidth / 3);
			const int shiftY = -(std::min)(90, frame.viewportHeight / 10);
			glViewport(shiftX, shiftY, frame.viewportWidth, frame.viewportHeight);
			// Fill the margins outside the shifted volume texture with its clear color.
			glPushAttrib(GL_COLOR_BUFFER_BIT);
			glClearColor(64.0f / 255, 0, 128.0f / 255, 0);
			glClear(GL_COLOR_BUFFER_BIT);
			glPopAttrib();
		}
		else glViewport(0, 0, frame.viewportWidth, frame.viewportHeight);

		if (initializePixelBuffer(frame.viewportWidth, frame.viewportHeight)) {
			const int method = m_subLayer == SubLayer::MarchingCubes ? 3 : 2;
			const bool ready = renderSPVolumeToPBO(
				*this,
				method,
				frame.viewportWidth,
				frame.viewportHeight,
				frame.thetaRad,
				frame.phiRad,
				view.volumeRenderZs,
				0.0f,
				0.0f);
			if (ready) {
				renderSPVolumeTexture();
				if (showingReference()) drawReference(view);
			}
		}

		if (m_subLayer == SubLayer::VolumeRender) {
			renderSPVolumeInjectionVoxelPreview(
				*this, frame.thetaRad, frame.phiRad, view.volumeRenderZs);
			if (!comparing)
				renderSPVolumeInjectionEditTargetPreview(
					*this, frame.thetaRad, frame.phiRad, view.volumeRenderZs);
			if (m_assemblyNode == AssemblyNode::OffsetObject)
				renderSPVolumeOffsetGrid(
					*this, frame.thetaRad, frame.phiRad, view.volumeRenderZs);
		}
		else if (m_marchingCubes && m_marchingCubes->hasTriangleData()) {
			m_marchingCubes->renderWireframe(
				frame.thetaRad, frame.phiRad, view.volumeRenderZs);
		}

		// An axis-aligned rail would otherwise be hidden by the RGB axis on top.
		if (m_compareStage != CompareStage::Distance)
			renderSPVolumeOrientationAxes(*this, frame.thetaRad, frame.phiRad);
		glPopAttrib();
		return;
	}

	if (!m_anchorPlaced || (!layer2 && !referenceOrShape)) return;

	const bool showWorkplane =
		m_subLayer == SubLayer::Reference &&
		m_selectionArmed && !m_selectedParticle && !m_subLayerPanelOpen;

	const bool finalPreview = subLinkPreviewActive();
	const bool useMesh = finalPreview ? m_subLinkPreviewBase != nullptr :
		m_particleRenderMode == ParticleRenderMode::Mesh;
	const bool fillBounds = m_meshBoundMode == MeshBoundMode::Fill;
	const bool wireframe = m_displayMode == DisplayMode::Wireframe;
	const bool showCollision = m_displayMode == DisplayMode::RenderAndCollision;
	const bool showCage = (m_subLayer == SubLayer::ShapeEdit ||
		m_subLayer == SubLayer::SubLinkEdit) && m_renderCageVisible;

	renderer.setParticleHighlighted(
		m_selectedParticle &&
		(m_subLayer == SubLayer::Reference || m_subLayer == SubLayer::ShapeEdit ||
		 m_subLayer == SubLayer::SubLinkEdit));

	// Draw enabled attachment meshes together in the authoring branch.
	std::array<EuclidRenderer::SubLinkMeshPreview, kSubLinkSlotCount> attachments{};
	size_t attachmentCount = 0;
	const bool subLinkEditing = m_subLayer == SubLayer::SubLinkEdit;
	const auto& selectedSlot = m_subLinkSlots[m_selectedSubLink];
	const auto asFloat3 = [](const vitru::Vec3& v) { return make_float3(v.x, v.y, v.z); };
	const auto transformFor = [&](int i) {
		return vitru::evaluateSubLinkPreview(subLinkDefinition(i),
			finalPreview ? m_subLinkPreviewPoses[i] : vitru::SubLinkPreviewPose{});
	};
	if (subLinkEditing || finalPreview || (m_subLinkAuthoringStarted && useMesh)) {
		for (int i = 0; i < kSubLinkSlotCount; ++i) {
			const auto& slot = m_subLinkSlots[i];
			if (!slot.enabled || !slot.attachmentMesh) continue;
			const auto pose = transformFor(i);
			attachments[attachmentCount++] = { &slot.attachmentMesh->mesh,
				asFloat3(pose.centerOffset), make_float3(0, 0, 0), slot.meshRotationDeg,
				slot.meshScale, asFloat3(pose.motionRotationDegrees) };
		}
	}
	const auto selectedPose = transformFor(m_selectedSubLink);
	const float3 posedOffset = make_float3(selectedPose.centerOffset.x - selectedSlot.jointOffset.x,
		selectedPose.centerOffset.y - selectedSlot.jointOffset.y, selectedPose.centerOffset.z - selectedSlot.jointOffset.z);
	const bool showJoint = selectedSlot.enabled && ((subLinkEditing && m_subLinkNode != SubLinkNode::Preview) ||
		(finalPreview && m_subLinkPreviewGuides));
	const bool showMeshCenter = showJoint && (finalPreview || m_subLinkNode != SubLinkNode::JointOffset);
	std::array<EuclidRenderer::SubLinkEmitterPreview, kSubLinkEmitterCount> emitters{};
	size_t emitterCount = 0;
	if (showJoint && (finalPreview || (m_subLinkNode == SubLinkNode::ConfigureJoint && m_subLinkEmitterPanel))) {
		for (int i = 0; i < kSubLinkEmitterCount; ++i) {
			const auto& emitter = selectedSlot.emitters[i];
			if (!emitter.enabled) continue;
			const auto offset = vitru::rotateSubLinkPreviewVector(selectedPose, emitter.offset);
			const auto localDir = vitru::rotateSubLinkVectorXYZ({ 0, 0, 1 },
				{ static_cast<float>(emitter.pitchDeg), static_cast<float>(emitter.yawDeg), 0 });
			const auto direction = vitru::rotateSubLinkPreviewVector(selectedPose, localDir);
			const float3 color = emitter.type == SubLinkEmitterType::FX ? make_float3(1.0f, 0.55f, 0.2f) :
				emitter.type == SubLinkEmitterType::Thruster ? make_float3(0.8f, 0.4f, 1.0f) :
				emitter.type == SubLinkEmitterType::Spawn ? make_float3(0.1f, 0.85f, 1.0f) : make_float3(0.85f, 0.85f, 0.85f);
			emitters[emitterCount++] = {
				make_float3(selectedPose.centerOffset.x + offset.x, selectedPose.centerOffset.y + offset.y,
					selectedPose.centerOffset.z + offset.z), asFloat3(direction), color, !finalPreview && i == selectedSlot.selectedEmitter
			};
		}
	}

	renderer.displayParticleWorkspace(
		frame.thetaRad,
		frame.phiRad,
		frame.particleWorkspaceZs,
		m_workplaneSlice,
		showWorkplane,
		m_selectedParticle && !finalPreview,
		m_hoverValid,
		m_hoverX,
		m_hoverY,
		useMesh,
		fillBounds,
		wireframe,
		showCollision,
		showCage,
		showJoint ? &selectedSlot.jointOffset : nullptr,
		showMeshCenter ? &posedOffset : nullptr,
		attachments.data(), attachmentCount, emitters.data(), emitterCount);
}

bool SingleParticleWorkspace::handleInput(
	const WorkspaceInputEvent& input,
	WorkspaceServices& services) {

	if (!services.arbiter) return false;

	// Capture Q, TAB and E here, before Back, panel navigation or direct MC shortcuts.
	if (m_compareStage != CompareStage::Idle && services.arbiter->isActiveWorkspace()) {
		if (input.action == WorkspaceInputAction::PointerMove ||
			input.action == WorkspaceInputAction::PointerDown ||
			input.action == WorkspaceInputAction::PointerUp ||
			input.action == WorkspaceInputAction::ZoomIn ||
			input.action == WorkspaceInputAction::ZoomOut) return false;
		handleComparison(input.action);
		updateCameraIntent(services);
		return true;
	}

	if (input.action == WorkspaceInputAction::Back) {
		backOneLayer(services);
		return true;
	}

	if (services.arbiter->isDomainSelection())
		return handleLayer1Input(input, services);

	if (services.arbiter->isWorkspaceConfiguration())
		return handleLayer2Input(input, services);

	if (services.arbiter->isActiveWorkspace()) {

		const bool handled = handleLayer3Input(input, services);

		// ---------------------------------------------------------
		// Layer-3 input can change camera-relevant workspace state:
		//
		//     selection armed
		//     particle selected
		//     sub-layer panel visibility
		//     active sub-layer
		//     assembly mode
		//
		// Re-resolve the workspace camera after every successfully
		// handled Layer-3 event.
		//
		// This is the cartridge-local equivalent of GOLD's old
		// syncCameraBehaviorFromArbiter() pass.
		// ---------------------------------------------------------
		if (handled) updateCameraIntent(services);

		return handled;
	}

	return false;
}

bool SingleParticleWorkspace::handleLayer1Input(
	const WorkspaceInputEvent& input,
	WorkspaceServices& services) {

	switch (input.action) {
	case WorkspaceInputAction::Previous:
		moveLayer1Cursor(-1);
		return true;

	case WorkspaceInputAction::Next:
		moveLayer1Cursor(+1);
		return true;

	case WorkspaceInputAction::Decrease:
		adjustLayer1Value(-1, services);
		return true;

	case WorkspaceInputAction::Increase:
		adjustLayer1Value(+1, services);
		return true;

	case WorkspaceInputAction::Activate:
		activateLayer1(services);
		return true;

	default:
		return false;
	}
}

bool SingleParticleWorkspace::handleLayer2Input(
	const WorkspaceInputEvent& input,
	WorkspaceServices& services) {

	switch (input.action) {
	case WorkspaceInputAction::Previous:
		moveLayer2Cursor(-1);
		return true;
	case WorkspaceInputAction::Next:
		moveLayer2Cursor(+1);
		return true;
	case WorkspaceInputAction::Decrease:
		adjustLayer2Value(-1);
		placeAnchor();
		syncParticleRendering(services);
		return true;
	case WorkspaceInputAction::Increase:
		adjustLayer2Value(+1);
		placeAnchor();
		syncParticleRendering(services);
		return true;
	case WorkspaceInputAction::Activate:
		activateLayer2(services);
		return true;
	default:
		return false;
	}
}

bool SingleParticleWorkspace::handleLayer3Input(
	const WorkspaceInputEvent& input,
	WorkspaceServices& services) {

	if (input.action == WorkspaceInputAction::Toggle) {
		toggleSubLayerPanel();
		return true;
	}

	if (input.action == WorkspaceInputAction::PointerMove) {
		if (m_subLayer == SubLayer::Reference && m_selectionArmed &&
			!m_selectedParticle && !m_subLayerPanelOpen) {
			updateHover(input.x, input.y);
			return true;
		}
		return false;
	}

	if (input.action == WorkspaceInputAction::PointerDown &&
		input.button == GLUT_LEFT_BUTTON &&
		m_subLayer == SubLayer::Reference && m_selectionArmed &&
		!m_selectedParticle && !m_subLayerPanelOpen) {
		updateHover(input.x, input.y);
		return trySelectParticle(input.x, input.y);
	}

	if (m_subLayerPanelOpen && m_selectedParticle) {
		if (input.action == WorkspaceInputAction::Previous ||
			input.action == WorkspaceInputAction::Next) {
			const int count = activePanelItemCount();
			if (count > 0) {
				const int direction = input.action == WorkspaceInputAction::Previous
					? -1 : 1;
				for (int attempt = 0; attempt < count; ++attempt) {
					m_activePanelItem =
						(m_activePanelItem + direction + count) % count;
					const bool disabledApply =
						m_subLayer == SubLayer::VolumeRender &&
						m_assemblyNode == AssemblyNode::OffsetObject &&
						((hasInjectionVoxelSelected() && isEditingInjectionVoxel0() &&
							m_activePanelItem == 4) ||
							(!hasInjectionVoxelSelected() && m_activePanelItem == 2)) &&
						!canApplyVolumeToBase();
					if (!disabledApply && (!subLinkPreviewActive() || subLinkPreviewRowAvailable(m_activePanelItem))) break;
				}
			}
			if (subLinkPreviewActive() && m_activePanelItem >= 1 && m_activePanelItem <= 3)
				m_subLinkPreviewMotionRow = m_activePanelItem;
			if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode == SubLinkNode::ConfigureJoint)
				m_subLinkLimitField = 0;
			return true;
		}
		if (input.action == WorkspaceInputAction::Decrease ||
			input.action == WorkspaceInputAction::Increase) {
			adjustSubLayerPanelItem(
				input.action == WorkspaceInputAction::Decrease ? -1 : 1,
				services);
			return true;
		}
		if (input.action == WorkspaceInputAction::Activate) {
			activateSubLayerPanelItem(services);
			return true;
		}
	}

	if (subLinkPreviewActive() && !m_subLayerPanelOpen) {
		using Action = WorkspaceInputAction;
		switch (input.action) {
		case Action::Previous: cyclePreviewSubLink(-1); return true;
		case Action::Next: cyclePreviewSubLink(1); return true;
		case Action::Decrease: adjustSubLinkPreviewItem(m_subLinkPreviewMotionRow, -1); return true;
		case Action::Increase: adjustSubLinkPreviewItem(m_subLinkPreviewMotionRow, 1); return true;
		case Action::Activate: m_subLinkPreviewPoses[m_selectedSubLink] = {}; return true;
		default: break;
		}
	}
	if (input.action == WorkspaceInputAction::Activate) {
		if (m_subLayer == SubLayer::Reference) {
			handleReferencePrimaryAction();
			return true;
		}
		// GOLD deliberately does not auto-advance ShapeEdit with E.
		if (m_subLayer == SubLayer::ShapeEdit || m_subLayer == SubLayer::SubLinkEdit) return true;
		if (m_subLayer == SubLayer::VolumeRender) {
			if (m_assemblyNode == AssemblyNode::Preview)
				enterMarchingCubes(services);
			else if (m_assemblyNode == AssemblyNode::EditObject) {
				m_assemblyNode = AssemblyNode::OffsetObject;
				m_activePanelItem = 0;
			}
			else if (m_assemblyNode == AssemblyNode::OffsetObject) {
				if (canApplyVolumeToBase()) {
					m_assemblyNode = AssemblyNode::ApplyToBase;
					m_activePanelItem = 0;
				}
			}
			else if (commitSPWorkingVolume(*this)) finalizeCommittedBase();
			updateCameraIntent(services);
			return true;
		}
		if (m_subLayer == SubLayer::MarchingCubes) {
			returnFromMarchingCubesToReference();
			updateCameraIntent(services);
			return true;
		}
	}

	if ((input.action == WorkspaceInputAction::Previous ||
		input.action == WorkspaceInputAction::Next) &&
		m_subLayer == SubLayer::Reference && m_selectionArmed &&
		!m_selectedParticle && !m_subLayerPanelOpen) {
		const int delta = input.action == WorkspaceInputAction::Previous ? 1 : -1;
		m_workplaneSlice = std::max(-64, std::min(64, m_workplaneSlice + delta));
		if (std::abs(m_workplaneSlice) > 1) m_selectedParticle = false;
		return true;
	}

	if (m_subLayer == SubLayer::SubLinkEdit &&
		m_subLinkNode == SubLinkNode::MeshAttachment && !m_subLayerPanelOpen) {
		auto& slot = m_subLinkSlots[m_selectedSubLink];
		if (!slot.enabled) return false;
		using Action = WorkspaceInputAction;
		switch (input.action) {
		case Action::Previous:
		case Action::Next:
			slot.jointCommitted = false;
			slot.meshScale = (std::max)(0.10f, slot.meshScale +
				(input.action == Action::Previous ? 0.05f : -0.05f));
			return true;
		case Action::Decrease:
		case Action::Increase: {
			slot.jointCommitted = false;
			float& angle = slot.meshRotationAxis == ObjectRotationMode::Yaw ? slot.meshRotationDeg.y :
				slot.meshRotationAxis == ObjectRotationMode::Roll ? slot.meshRotationDeg.z : slot.meshRotationDeg.x;
			angle = std::fmod(angle + kSubLinkRotationSteps[slot.rotationIncrementIndex] *
				(input.action == Action::Decrease ? -1.0f : 1.0f), 360.0f);
			return true;
		}
		default: break;
		}
	}
	if (handleVolumeDirectInput(input)) return true;

	return false;
}

void SingleParticleWorkspace::moveLayer1Cursor(int direction) {
	m_layer1Item = cycleEnum(
		m_layer1Item,
		static_cast<int>(Layer1Item::Count),
		direction);
}

void SingleParticleWorkspace::adjustLayer1Value(int direction, WorkspaceServices& services) {
	if (direction == 0) return;

	// =====================================================
	// [1] SWITCH GRID_3D WORKSPACE
	// =====================================================
	if (m_layer1Item == Layer1Item::Workspace) {

		if (!services.arbiter) return;

		services.arbiter->setActiveWorkspace(
			direction < 0
			? TheArbiter::WorkspaceId::GRAPH_3D
			: TheArbiter::WorkspaceId::LINKED_PARTICLES_MCAD
		);

		return;
	}

	// =====================================================
	// [2] PARTICLE TYPE
	// =====================================================
	if (m_layer1Item ==
		Layer1Item::ParticleType) {

		m_objectType =
			cycleEnum(
				m_objectType,
				static_cast<int>(ObjectType::Count),
				direction
			);
	}
}

void SingleParticleWorkspace::activateLayer1(WorkspaceServices& services) {
	if (m_layer1Item != Layer1Item::Configure ||
		m_objectType != ObjectType::Static || 
		!services.arbiter) return;

	services.arbiter->setActiveWorkspace(TheArbiter::WorkspaceId::SINGLE_PARTICLE_MCAD);
	services.arbiter->setApplicationLayer(TheArbiter::ApplicationLayer::WORKSPACE_CONFIGURATION);
	
	m_layer2Item = Layer2Item::Color;

	placeAnchor();
	syncParticleRendering(services);
	updateCameraIntent(services);
}

void SingleParticleWorkspace::moveLayer2Cursor(int direction) {
	m_layer2Item = cycleEnum(
		m_layer2Item,
		static_cast<int>(Layer2Item::Count),
		direction);
}

void SingleParticleWorkspace::adjustLayer2Value(int direction) {
	switch (m_layer2Item) {
	case Layer2Item::Color:
		m_particleColor = cycleEnum(
			m_particleColor,
			static_cast<int>(ParticleColor::Count),
			direction);
		break;
	case Layer2Item::Radius:
		m_particleRadius = std::max(
			kParticleRadiusMin,
			std::min(kParticleRadiusMax,
				m_particleRadius + (direction < 0 ? -kParticleRadiusStep : kParticleRadiusStep)));
		break;
	case Layer2Item::RenderMode:
		m_particleRenderMode = cycleEnum(
			m_particleRenderMode,
			static_cast<int>(ParticleRenderMode::Count),
			direction);
		break;
	default:
		break;
	}
}

void SingleParticleWorkspace::activateLayer2(WorkspaceServices& services) {
	if (m_layer2Item != Layer2Item::Run || !services.arbiter) return;

	services.arbiter->setApplicationLayer(
		TheArbiter::ApplicationLayer::ACTIVE_WORKSPACE);
	resetRuntimeTraversal();
	placeAnchor();
	syncParticleRendering(services);
	updateCameraIntent(services);
}

void SingleParticleWorkspace::backOneLayer(WorkspaceServices& services) {
	if (!services.arbiter) return;

	if (services.arbiter->isDomainSelection()) {
		
		services.arbiter->requestReturnToGlobalShell(
			TheArbiter::WorkspaceDomain::GRID_3D
		);

		return;
	}

	if (services.arbiter->isWorkspaceConfiguration()) {
		services.arbiter->setApplicationLayer(TheArbiter::ApplicationLayer::DOMAIN_SELECTION);
		m_anchorPlaced = false;

		if (services.renderer) services.renderer->setParticleHighlighted(false);
		updateCameraIntent(services);
		return;
	}

	if (!services.arbiter->isActiveWorkspace()) return;

	// =========================================================
	// SUB-LAYER 1 -> SUB-LAYER 0
	//
	// Q means structural sub-layer traversal.
	//
	// Keep:
	//     particle selected
	//     panel visible
	//
	// Only the panel CONTENT changes.
	// =========================================================

	// =========================================================
	// SUB-LAYER 0
	// =========================================================
	if (m_subLayer == SubLayer::Reference) {

		// -----------------------------------------------------
		// Panel currently open:
		//
		// Q only closes the panel.
		//
		// Particle remains selected/highlighted.
		// -----------------------------------------------------
		if (m_subLayerPanelOpen) {

			m_subLayerPanelOpen = false;
			m_activePanelItem = 0;

			updateCameraIntent(services);

			return;
		}

		// -----------------------------------------------------
		// Particle still selected/highlighted:
		//
		// Q is intentionally a no-op.
		// E owns deselection.
		// -----------------------------------------------------
		if (m_selectedParticle) return;
		
		// -----------------------------------------------------
		// XY workplane still armed:
		//
		// Q is intentionally a no-op.
		//
		// E owns workplane disengagement.
		// -----------------------------------------------------
		if (m_selectionArmed) return;

		// -----------------------------------------------------
		// TRUE Layer-3 runtime state:
		//
		//     no panel
		//     no selected particle
		//     no armed XY workplane
		//
		// NOW Q may structurally return to Layer 2.
		// -----------------------------------------------------
		services.arbiter->setApplicationLayer(TheArbiter::ApplicationLayer::WORKSPACE_CONFIGURATION);

		m_activePanelItem = 0;
		m_hoverValid = false;
		m_workplaneSlice = 0;

		updateCameraIntent(services);

		return;
	}

	if (subLinkPreviewActive()) {
		leaveSubLinkPreview(false, services);
		return;
	}
	if (m_subLayer == SubLayer::MarchingCubes) {
		m_subLayer = SubLayer::VolumeRender;
		m_assemblyNode = AssemblyNode::Preview;
		m_subLayerPanelOpen = true;
		m_activePanelItem = 0;
	}
	else if (m_subLayer == SubLayer::VolumeRender && m_assemblyNode != AssemblyNode::Preview) {
		m_assemblyNode = 
			static_cast<AssemblyNode>(static_cast<int>(m_assemblyNode) - 1);

		m_activePanelItem = 0;
	}
	else if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode != SubLinkNode::Preview) {
		if (m_subLinkNode == SubLinkNode::ConfigureJoint && m_subLinkEmitterPanel) {
			m_subLinkEmitterPanel = false;
		} else {
			m_subLinkNode = static_cast<SubLinkNode>(static_cast<int>(m_subLinkNode) - 1);
			m_subLinkEmitterPanel = false;
		}
		m_subLinkLimitField = 0;
		m_subLayerPanelOpen = true;
		m_activePanelItem = 0;
	}
	else if (m_subLayer == SubLayer::VolumeRender || m_subLayer == SubLayer::SubLinkEdit) {
		m_subLayer = SubLayer::ShapeEdit;
		m_subLayerPanelOpen = true;
		m_activePanelItem = 0;
	}
	else if (m_subLayer == SubLayer::ShapeEdit) {
		m_subLayer = SubLayer::Reference;
		m_subLayerPanelOpen = true;
		m_activePanelItem = 0;
		updateCameraIntent(services);
	}
	else {
		services.arbiter->setApplicationLayer(
			TheArbiter::ApplicationLayer::WORKSPACE_CONFIGURATION);
		m_selectionArmed = false;
		m_selectedParticle = false;
		m_hoverValid = false;
		m_subLayerPanelOpen = false;
		m_workplaneSlice = 0;
		m_assemblyNode = AssemblyNode::Preview;
	}

	updateCameraIntent(services);
}

void SingleParticleWorkspace::placeAnchor() {
	if (!m_particleSystem) return;

	m_particleSystem->setParticleRadius(m_particleRadius);
	const float color[3][4] = {
		{ 1.0f, 0.0f, 0.0f, 1.0f },
		{ 0.0f, 0.25f, 1.0f, 1.0f },
		{ 0.0f, 1.0f, 0.25f, 1.0f }
	};
	const int colorIndex = static_cast<int>(m_particleColor);
	m_particleSystem->setUniformParticleColor(
		color[colorIndex][0], color[colorIndex][1],
		color[colorIndex][2], color[colorIndex][3]);

	float position[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	float velocity[4] = { 0.0f, 0.0f, 0.0f, m_particleRadius };
	float acceleration[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	m_particleSystem->setParticle(ParticleSystem::POSITION, 0, position);
	m_particleSystem->setParticle(ParticleSystem::VELOCITY, 0, velocity);
	m_particleSystem->setParticle(ParticleSystem::ACCELERATION, 0, acceleration);
	m_particleRadii[0] = m_particleRadius;
	m_anchorPlaced = true;
}

void SingleParticleWorkspace::syncParticleRendering(WorkspaceServices& services) {
	if (!services.renderer || !m_particleSystem || m_particleRadii.empty()) return;
	EuclidRenderer& renderer = *services.renderer;
	renderer.setParticleSystem(m_particleSystem.get());
	renderer.setParticleRadius(m_particleSystem->getParticleRadius());
	renderer.setColorBuffer(m_particleSystem->getColorBuffer());
	renderer.setRadiusBuffer(m_particleSystem->getRadiiBuffer());
	renderer.setVertexBuffer(m_particleSystem->getCurrentReadBuffer(), 1);
	renderer.setRadius(m_particleRadii.data(), 1);
}

void SingleParticleWorkspace::updateCameraIntent(WorkspaceServices& services) const {
	if (!services.camera || !services.arbiter) return;
	// Layer 1 still displays the whole grid. Close-up cameras belong to the model editor.
	if (services.arbiter->isDomainSelection()) {
		services.camera->setBehaviorMode(CameraProcessor::CAM_STANDARD_3D_ORBIT);
		return;
	}
	if (services.arbiter->isActiveWorkspace()) {
		if (m_subLayer == SubLayer::VolumeRender)
			services.camera->setBehaviorMode(CameraProcessor::CAM_SINGLE_PARTICLE_VOLUME);
		else if (m_subLayer == SubLayer::MarchingCubes)
			services.camera->setBehaviorMode(CameraProcessor::CAM_SINGLE_PARTICLE_MARCHING_CUBES);
		else if (m_subLayer == SubLayer::Reference && m_selectionArmed &&
			!m_selectedParticle && !m_subLayerPanelOpen)
			services.camera->setBehaviorMode(CameraProcessor::CAM_SINGLE_PARTICLE_WORKPLANE_LOCKED);
		else
			services.camera->setBehaviorMode(CameraProcessor::CAM_SINGLE_PARTICLE_ORBIT_CLOSE);
	}
	else {
		services.camera->setBehaviorMode(CameraProcessor::CAM_SINGLE_PARTICLE_ORBIT_CLOSE);
	}
}

void SingleParticleWorkspace::resetRuntimeTraversal() {
	resetComparison();
	resetSubLinkSlots();
	m_subLayer = SubLayer::Reference;
	m_activePanelItem = 0;
	m_selectionArmed = false;
	m_selectedParticle = false;
	m_hoverValid = false;
	m_hoverX = 0.0f;
	m_hoverY = 0.0f;
	m_workplaneSlice = 0;
	m_subLayerPanelOpen = false;
	m_assemblyNode = AssemblyNode::Preview;
}

void SingleParticleWorkspace::handleReferencePrimaryAction() {
	if (m_selectedParticle) {
		m_selectedParticle = false;
		m_selectionArmed = true;
		m_subLayerPanelOpen = false;
		m_activePanelItem = 0;
		return;
	}
	if (!m_selectionArmed) {
		m_selectionArmed = true;
		m_subLayerPanelOpen = false;
		m_activePanelItem = 0;
		return;
	}
	m_selectionArmed = false;
	m_hoverValid = false;
	m_hoverX = 0.0f;
	m_hoverY = 0.0f;
	m_subLayerPanelOpen = false;
	m_activePanelItem = 0;
}

void SingleParticleWorkspace::toggleSubLayerPanel() {
	if (!m_selectedParticle) {
		m_subLayerPanelOpen = false;
		m_activePanelItem = 0;
		return;
	}
	m_subLayerPanelOpen = !m_subLayerPanelOpen;
	if (m_subLayerPanelOpen) m_activePanelItem = 0;
}

int SingleParticleWorkspace::activePanelItemCount() const {
	if (m_subLayer == SubLayer::Reference) return 4;
	if (m_subLayer == SubLayer::ShapeEdit) return 7;
	if (m_subLayer == SubLayer::SubLinkEdit) {
		if (m_subLinkNode == SubLinkNode::ConfigureJoint)
			return m_subLinkEmitterPanel ? 10 : subLinkJointLimitRowCount() + 4;
		return m_subLinkNode == SubLinkNode::MeshAttachment ? 7 : 6;
	}
	if (subLinkPreviewActive()) return 9;
	if (m_subLayer == SubLayer::MarchingCubes) return 5;
	if (m_assemblyNode == AssemblyNode::Preview) return 5;
	if (m_assemblyNode == AssemblyNode::ApplyToBase) return 3;
	if (m_assemblyNode == AssemblyNode::EditObject) {
		if (!hasInjectionVoxelSelected()) return 4;
		return isEditingInjectionVoxel1() ? 4 : 5;
	}
	if (!hasInjectionVoxelSelected()) return 4;
	return isEditingInjectionVoxel1() ? 4 : 6;
}

void SingleParticleWorkspace::adjustSubLayerPanelItem(
	int direction,
	WorkspaceServices& services) {
	if (m_subLayer == SubLayer::Reference) {
		if (m_activePanelItem == 0)
			m_collisionShape = cycleEnum(m_collisionShape,
				static_cast<int>(CollisionShape::Count), direction);
		return;
	}
	if (m_subLayer == SubLayer::ShapeEdit) {
		switch (m_activePanelItem) {
		case 0:
			m_particleRenderMode = cycleEnum(m_particleRenderMode,
				static_cast<int>(ParticleRenderMode::Count), direction);
			syncParticleRendering(services);
			break;
		case 1:
			m_meshBoundMode = cycleEnum(m_meshBoundMode,
				static_cast<int>(MeshBoundMode::Count), direction);
			break;
		case 2:
			m_displayMode = cycleEnum(m_displayMode,
				static_cast<int>(DisplayMode::Count), direction);
			break;
		case 3: m_renderCageVisible = !m_renderCageVisible; break;
		default: break;
		}
		return;
	}
	if (m_subLayer == SubLayer::SubLinkEdit) {
		if (direction == 0) return;
		const int step = direction < 0 ? -1 : 1;
		if (m_subLinkNode == SubLinkNode::Preview && m_activePanelItem == 0) {
			m_selectedSubLink = (m_selectedSubLink + step + kSubLinkSlotCount) % kSubLinkSlotCount;
		}
		else if (m_subLinkNode == SubLinkNode::ConfigureJoint) {
			adjustSubLinkNode3Value(direction);
		}
		else if (m_subLinkNode == SubLinkNode::JointOffset || m_subLinkNode == SubLinkNode::MeshAttachment) {
			auto& slot = m_subLinkSlots[m_selectedSubLink];
			if (!slot.enabled) return;
			// Snap to the same precision presented in the three offset rows.
			auto adjust = [&](float& value) {
				value = std::round(value / kSubLinkOffsetStep + static_cast<float>(step)) * kSubLinkOffsetStep;
			};
			const bool mesh = m_subLinkNode == SubLinkNode::MeshAttachment;
			auto& offset = mesh ? slot.meshOffset : slot.jointOffset;
			if (m_activePanelItem < 3 || (!mesh && m_activePanelItem == 3)) slot.jointCommitted = false;
			switch (m_activePanelItem) {
			case 0: adjust(offset.x); break;
			case 1: adjust(offset.y); break;
			case 2: adjust(offset.z); break;
			case 3:
				if (!mesh) slot.jointType = cycleEnum(slot.jointType,
					static_cast<int>(SubLinkJointType::Count), direction);
				break;
			case 4:
				if (mesh) slot.rotationIncrementIndex =
					(slot.rotationIncrementIndex + step + kSubLinkRotationStepCount) % kSubLinkRotationStepCount;
				break;
			default: break;
			}
		}
		return;
	}
	if (subLinkPreviewActive()) {
		adjustSubLinkPreviewItem(m_activePanelItem, direction);
		return;
	}
	if (m_subLayer != SubLayer::VolumeRender ||
		m_assemblyNode == AssemblyNode::ApplyToBase) return;
	if (m_assemblyNode == AssemblyNode::Preview) {
		if (m_activePanelItem == 0) cycleInjectionVoxelSelection(direction);
		return;
	}
	if (m_assemblyNode == AssemblyNode::EditObject) {
		if (hasInjectionVoxelSelected()) {
			switch (m_activePanelItem) {
			case 0: cycleVolumeEditTarget(direction); break;
			case 1: cycleVolumePrimitiveSelection(direction); break;
			case 2:
				if (isEditingInjectionVoxel0()) cycleRotationIncrement(direction);
				break;
			case 3:
				if (isEditingInjectionVoxel1()) cycleMirrorMode(direction);
				break;
			default: break;
			}
		}
		else if (m_activePanelItem == 0)
			cycleVolumePrimitiveSelection(direction);
		else if (m_activePanelItem == 1)
			cycleRotationIncrement(direction);
		return;
	}
	if (hasInjectionVoxelSelected()) {
		switch (m_activePanelItem) {
		case 0: cycleVolumeEditTarget(direction); break;
		case 1: cycleOffsetVector(direction); break;
		case 2: cycleOffsetIncrement(direction); break;
		case 3:
			if (isEditingInjectionVoxel0()) adjustInjectionRail(direction);
			else cycleVolumeInjectionMode(direction);
			break;
		default: break;
		}
	}
	else if (m_activePanelItem == 0) cycleOffsetVector(direction);
	else if (m_activePanelItem == 1) cycleOffsetIncrement(direction);
}

void SingleParticleWorkspace::activateSubLayerPanelItem(
	WorkspaceServices& services) {
	if (m_subLayer == SubLayer::Reference) {
		if (m_activePanelItem == 1)
			m_pendingHostRequest = HostRequest::LoadStaticParticle;
		else if (m_activePanelItem == 2)
			m_pendingHostRequest = HostRequest::SaveStaticParticleAs;
		else if (m_activePanelItem == 3) {
			m_subLayer = SubLayer::ShapeEdit;
			m_subLayerPanelOpen = true;
			m_activePanelItem = 0;
			updateCameraIntent(services);
		}
		return;
	}
	if (m_subLayer == SubLayer::ShapeEdit) {
		if (m_activePanelItem <= 3) {
			adjustSubLayerPanelItem(1, services);
		}
		else if (m_activePanelItem == 4) {
			m_subLayer = SubLayer::VolumeRender;
			m_assemblyNode = AssemblyNode::Preview;
			m_subLayerPanelOpen = true;
			m_activePanelItem = 0;
			markVolumeDirty();
			updateCameraIntent(services);
		}
		else if (m_activePanelItem == 5) {
			enterSubLinkAuthoring(services);
		}
		else if (m_activePanelItem == 6) {
			m_subLayer = SubLayer::Reference;
			m_subLayerPanelOpen = true;
			m_activePanelItem = 0;
			updateCameraIntent(services);
		}
		return;
	}
	if (m_subLayer == SubLayer::SubLinkEdit) {
		activateSubLinkPanelItem(m_activePanelItem, services);
		return;
	}
	if (subLinkPreviewActive()) {
		activateSubLinkPreviewItem(m_activePanelItem, services);
		return;
	}
	if (m_subLayer == SubLayer::MarchingCubes) {
		switch (m_activePanelItem) {
		case 0: m_pendingHostRequest = HostRequest::SaveStaticParticle; break;
		case 1: m_pendingHostRequest = HostRequest::SaveStaticParticleAs; break;
		case 2: m_pendingHostRequest = HostRequest::ExportObj; break;
		case 3:
			returnFromMarchingCubesToPreview();
			break;
		case 4:
			returnFromMarchingCubesToReference();
			break;
		default: break;
		}
		updateCameraIntent(services);
		return;
	}

	switch (m_assemblyNode) {
	case AssemblyNode::Preview:
		if (m_activePanelItem == PREVIEW_LIST_REFERENCE)
			handleComparison(WorkspaceInputAction::Activate);
		else if (m_activePanelItem == 2) {
			m_assemblyNode = AssemblyNode::EditObject;
			m_activePanelItem = 0;
			markVolumeDirty();
		}
		else if (m_activePanelItem == 3) enterMarchingCubes(services);
		else if (m_activePanelItem == 4) backOneLayer(services);
		break;
	case AssemblyNode::EditObject:
		if (hasInjectionVoxelSelected()) {
			if (m_activePanelItem == 0) cycleVolumeEditTarget(1);
			else if (isEditingInjectionVoxel0() && m_activePanelItem == 3) {
				m_assemblyNode = AssemblyNode::OffsetObject;
				m_activePanelItem = 0;
			}
			else if (isEditingInjectionVoxel0() && m_activePanelItem == 4) {
				m_assemblyNode = AssemblyNode::Preview;
				m_activePanelItem = 0;
				markVolumeDirty();
			}
			else if (isEditingInjectionVoxel1() && m_activePanelItem == 2)
				commitBrushBase();
			else if (isEditingInjectionVoxel1() && m_activePanelItem == 3)
				cycleMirrorMode(1);
		}
		else if (m_activePanelItem == 2) {
			m_assemblyNode = AssemblyNode::OffsetObject;
			m_activePanelItem = 0;
		}
		else if (m_activePanelItem == 3) {
			m_assemblyNode = AssemblyNode::Preview;
			m_activePanelItem = 0;
			markVolumeDirty();
		}
		break;
	case AssemblyNode::OffsetObject:
		if (hasInjectionVoxelSelected()) {
			if (m_activePanelItem == 0) cycleVolumeEditTarget(1);
			else if (isEditingInjectionVoxel1() && m_activePanelItem == 3)
				cycleVolumeInjectionMode(1);
			else if (isEditingInjectionVoxel0() && m_activePanelItem == 4 &&
				canApplyVolumeToBase()) {
				m_assemblyNode = AssemblyNode::ApplyToBase;
				m_activePanelItem = 0;
			}
			else if (isEditingInjectionVoxel0() && m_activePanelItem == 5) {
				m_assemblyNode = AssemblyNode::EditObject;
				m_activePanelItem = 0;
			}
		}
		else if (m_activePanelItem == 2 && canApplyVolumeToBase()) {
			m_assemblyNode = AssemblyNode::ApplyToBase;
			m_activePanelItem = 0;
		}
		else if (m_activePanelItem == 3) {
			m_assemblyNode = AssemblyNode::EditObject;
			m_activePanelItem = 0;
		}
		break;
	case AssemblyNode::ApplyToBase:
		if (m_activePanelItem == 0) {
			if (commitSPWorkingVolume(*this)) finalizeCommittedBase();
		}
		else if (m_activePanelItem == 1) {
			m_assemblyNode = AssemblyNode::Preview;
			m_activePanelItem = 0;
			markVolumeDirty();
		}
		else if (m_activePanelItem == 2) {
			m_assemblyNode = AssemblyNode::OffsetObject;
			m_activePanelItem = 0;
		}
		break;
	default: break;
	}
}

bool SingleParticleWorkspace::handleVolumeDirectInput(
	const WorkspaceInputEvent& input) {
	if (m_subLayer != SubLayer::VolumeRender) return false;
	if (m_assemblyNode == AssemblyNode::EditObject) {
		switch (input.action) {
		case WorkspaceInputAction::Previous: adjustObjectScale(1); return true;
		case WorkspaceInputAction::Next: adjustObjectScale(-1); return true;
		case WorkspaceInputAction::Decrease: adjustObjectRotation(-1); return true;
		case WorkspaceInputAction::Increase: adjustObjectRotation(1); return true;
		case WorkspaceInputAction::Option0:
			m_objectTransformMode = ObjectTransformMode::Scale;
			resetObjectScale(); return true;
		case WorkspaceInputAction::Option1:
			m_objectEditMode = ObjectEditMode::ScaleWhole;
			m_objectTransformMode = ObjectTransformMode::Scale; return true;
		case WorkspaceInputAction::Option2:
			m_objectEditMode = ObjectEditMode::ScaleZ;
			m_objectTransformMode = ObjectTransformMode::Scale; return true;
		case WorkspaceInputAction::Option3:
			m_objectEditMode = ObjectEditMode::ScaleY;
			m_objectTransformMode = ObjectTransformMode::Scale; return true;
		case WorkspaceInputAction::Option4:
			m_objectEditMode = ObjectEditMode::ScaleX;
			m_objectTransformMode = ObjectTransformMode::Scale; return true;
		case WorkspaceInputAction::Option5:
			m_objectRotationMode = ObjectRotationMode::Pitch;
			m_objectTransformMode = ObjectTransformMode::Rotation; return true;
		case WorkspaceInputAction::Option6:
			m_objectRotationMode = ObjectRotationMode::Yaw;
			m_objectTransformMode = ObjectTransformMode::Rotation; return true;
		case WorkspaceInputAction::Option7:
			m_objectRotationMode = ObjectRotationMode::Roll;
			m_objectTransformMode = ObjectTransformMode::Rotation; return true;
		case WorkspaceInputAction::Option8:
			m_objectTransformMode = ObjectTransformMode::Rotation;
			resetObjectRotation(); return true;
		default: return false;
		}
	}
	if (m_assemblyNode == AssemblyNode::OffsetObject && !m_subLayerPanelOpen) {
		if (input.action == WorkspaceInputAction::Previous) {
			adjustObjectOffset(1); return true;
		}
		if (input.action == WorkspaceInputAction::Next) {
			adjustObjectOffset(-1); return true;
		}
	}
	return false;
}

const char* SingleParticleWorkspace::subLinkName(int slot) const {
	static const char* names[kSubLinkSlotCount] = {
		"LINK_00", "LINK_01", "LINK_02", "LINK_03"
	};
	return names[slot];
}

const char* SingleParticleWorkspace::subLinkJointTypeName(SubLinkJointType type) const {
	switch (type) {
	case SubLinkJointType::Revolute: return "REVOLUTE";
	case SubLinkJointType::Slide: return "SLIDE";
	default: return "NONE";
	}
}

const char* SingleParticleWorkspace::subLinkEmitterTypeName(SubLinkEmitterType type) const {
	switch (type) {
	case SubLinkEmitterType::Spawn: return "SPAWN";
	case SubLinkEmitterType::FX: return "FX";
	case SubLinkEmitterType::Thruster: return "THRUSTER";
	default: return "NONE";
	}
}

const char* SingleParticleWorkspace::subLinkEmitterName(int index) const {
	static const char* names[kSubLinkEmitterCount] = {
		"EMITTER_00", "EMITTER_01", "EMITTER_02", "EMITTER_03"
	};
	return names[index];
}

int SingleParticleWorkspace::subLinkJointLimitRowCount() const {
	switch (m_subLinkSlots[m_selectedSubLink].jointType) {
	case SubLinkJointType::Revolute: return 3;
	case SubLinkJointType::Slide: return 1;
	default: return 0;
	}
}

int SingleParticleWorkspace::subLinkEnabledEmitterCount() const {
	int count = 0;
	for (const auto& emitter : m_subLinkSlots[m_selectedSubLink].emitters)
		if (emitter.enabled) ++count;
	return count;
}

bool SingleParticleWorkspace::canSetSubLinkEmitterType(SubLinkEmitterType type) const {
	const auto& slot = m_subLinkSlots[m_selectedSubLink];
	if (!slot.enabled || !slot.emitters[slot.selectedEmitter].enabled ||
		type >= SubLinkEmitterType::Count) return false;
	if (type == SubLinkEmitterType::None || type == SubLinkEmitterType::FX) return true;
	for (int i = 0; i < kSubLinkEmitterCount; ++i)
		if (i != slot.selectedEmitter && slot.emitters[i].enabled && slot.emitters[i].type == type)
			return false;
	return true;
}

void SingleParticleWorkspace::setSubLinkEmitterType(SubLinkEmitterType type) {
	if (!canSetSubLinkEmitterType(type)) return;
	auto& slot = m_subLinkSlots[m_selectedSubLink];
	slot.emitters[slot.selectedEmitter].type = type;
	slot.jointCommitted = false;
}

void SingleParticleWorkspace::cycleSubLinkEmitterType(int direction) {
	const auto& slot = m_subLinkSlots[m_selectedSubLink];
	auto type = slot.emitters[slot.selectedEmitter].type;
	for (int i = 0; i < static_cast<int>(SubLinkEmitterType::Count); ++i) {
		type = cycleEnum(type, static_cast<int>(SubLinkEmitterType::Count), direction);
		if (canSetSubLinkEmitterType(type)) {
			setSubLinkEmitterType(type);
			return;
		}
	}
}

void SingleParticleWorkspace::adjustSubLinkNode3Value(int direction) {
	if (!direction) return;
	auto& slot = m_subLinkSlots[m_selectedSubLink];
	if (!slot.enabled) return;
	const int step = direction < 0 ? -1 : 1;
	const auto adjustOffset = [&](float& value) {
		value = std::round(value / kSubLinkOffsetStep + step) * kSubLinkOffsetStep;
	};
	if (m_subLinkEmitterPanel) {
		if (m_activePanelItem == 0) {
			slot.selectedEmitter = (slot.selectedEmitter + step + kSubLinkEmitterCount) % kSubLinkEmitterCount;
			return;
		}
		auto& emitter = slot.emitters[slot.selectedEmitter];
		if (!emitter.enabled) return;
		switch (m_activePanelItem) {
		case 3: adjustOffset(emitter.offset.x); break;
		case 4: adjustOffset(emitter.offset.y); break;
		case 5: adjustOffset(emitter.offset.z); break;
		case 6: emitter.pitchDeg = (emitter.pitchDeg + step + 360) % 360; break;
		case 7: emitter.yawDeg = (emitter.yawDeg + step + 360) % 360; break;
		case 8: cycleSubLinkEmitterType(direction); return;
		default: return;
		}
		slot.jointCommitted = false;
		return;
	}
	if (m_activePanelItem >= subLinkJointLimitRowCount()) return;
	if (slot.jointType == SubLinkJointType::Revolute) {
		auto& limit = slot.axisLimits[m_activePanelItem];
		if (m_subLinkLimitField == 0) limit.enabled = !limit.enabled;
		else if (m_subLinkLimitField == 1) limit.minDeg = std::clamp(limit.minDeg + step, -180, 0);
		else limit.maxDeg = std::clamp(limit.maxDeg + step, 0, 180);
	}
	else if (slot.jointType == SubLinkJointType::Slide) {
		float& value = m_subLinkLimitField == 0 ? slot.slideMin : slot.slideMax;
		adjustOffset(value);
		value = m_subLinkLimitField == 0 ? (std::min)(0.0f, value) : (std::max)(0.0f, value);
	}
	slot.jointCommitted = false;
}

void SingleParticleWorkspace::activateSubLinkNode3Item(int item, WorkspaceServices& services) {
	auto& slot = m_subLinkSlots[m_selectedSubLink];
	if (!slot.enabled) return;
	if (m_subLinkEmitterPanel) {
		auto& emitter = slot.emitters[slot.selectedEmitter];
		switch (item) {
		case 0: slot.selectedEmitter = (slot.selectedEmitter + 1) % kSubLinkEmitterCount; break;
		case 1:
			if (!emitter.enabled) { emitter = SubLinkEmitter{}; emitter.enabled = true; slot.jointCommitted = false; }
			break;
		case 2:
			if (emitter.enabled) { emitter = SubLinkEmitter{}; slot.jointCommitted = false; }
			break;
		case 8: cycleSubLinkEmitterType(1); break;
		case 9:
			m_subLinkEmitterPanel = false;
			m_subLayerPanelOpen = true;
			m_activePanelItem = subLinkJointLimitRowCount();
			m_subLinkLimitField = 0;
			updateCameraIntent(services);
			break;
		default: break;
		}
		return;
	}
	const int limitRows = subLinkJointLimitRowCount();
	if (item < limitRows) {
		m_subLinkLimitField = (m_subLinkLimitField + 1) % (slot.jointType == SubLinkJointType::Revolute ? 3 : 2);
		return;
	}
	switch (item - limitRows) {
	case 0:
		m_subLinkEmitterPanel = true;
		m_activePanelItem = 0;
		m_subLayerPanelOpen = true;
		break;
	case 1: {
		int spawnCount = 0, thrusterCount = 0;
		for (const auto& emitter : slot.emitters) if (emitter.enabled) {
			spawnCount += emitter.type == SubLinkEmitterType::Spawn;
			thrusterCount += emitter.type == SubLinkEmitterType::Thruster;
		}
		bool valid = spawnCount <= 1 && thrusterCount <= 1;
		if (slot.jointType == SubLinkJointType::Revolute)
			for (const auto& limit : slot.axisLimits)
				valid = valid && limit.minDeg >= -180 && limit.minDeg <= 0 && limit.maxDeg >= 0 && limit.maxDeg <= 180;
		if (slot.jointType == SubLinkJointType::Slide)
			valid = valid && std::isfinite(slot.slideMin) && std::isfinite(slot.slideMax) && slot.slideMin <= 0 && slot.slideMax >= 0;
		slot.jointCommitted = valid;
		break;
	}
	case 2:
		m_subLinkNode = SubLinkNode::Preview;
		m_activePanelItem = 0;
		m_subLayerPanelOpen = true;
		m_subLinkEmitterPanel = false;
		break;
	case 3:
		m_subLinkNode = SubLinkNode::MeshAttachment;
		m_activePanelItem = 0;
		m_subLayerPanelOpen = true;
		m_subLinkEmitterPanel = false;
		break;
	default: break;
	}
	m_subLinkLimitField = 0;
	updateCameraIntent(services);
}

void SingleParticleWorkspace::resetSubLinkSlots() {
	m_subLinkAuthoringStarted = false;
	m_subLinkNode = SubLinkNode::Preview;
	m_selectedSubLink = 0;
	m_subLinkEmitterPanel = false;
	m_subLinkLimitField = 0;
	m_subLinkSlots = {};
	m_subLinkSlots[0].enabled = true;
	m_subLinkPreviewPoses = {};
	m_subLinkPreviewBase.reset();
	m_subLinkPreviewMotionRow = 1;
	m_subLinkPreviewGuides = true;
}

bool SingleParticleWorkspace::prepareSubLinkPreviewBase(WorkspaceServices& services) {
	m_subLinkPreviewBase.reset();
	const auto* active = services.assetRepository ? services.assetRepository->activeStaticParticle() : nullptr;
	vitru::StaticParticleAsset base;
	if (!m_nativeBaseEdited && active && active->validate()) {
		base = *active; // Preserve canonical geometry and authored materials after loading.
	}
	else if (m_hasCommittedGeometry && m_marchingCubes && m_dBaseVolume) {
		// Extract the committed SDF, not an uncommitted injection or stale MC result.
		copyCommittedVolumeToPreview();
		m_marchingCubes->extract(m_dWorkingVolume, 0.0f);
		if (!m_marchingCubes->hasTriangleData()) return false;
		base.name = active && !active->name.empty() ? active->name : "Static Particle";
		base.mesh = m_marchingCubes->getCanonicalMesh();
		base.materials.emplace_back();
		base.source.kind = "NATIVE_SP_MCAD";
		base.volumetricSource.available = true;
		base.volumetricSource.file = "volume/base_volume.f32";
		base.volumetricSource.dimensions = { static_cast<std::uint32_t>(m_volumeSize.x),
			static_cast<std::uint32_t>(m_volumeSize.y), static_cast<std::uint32_t>(m_volumeSize.z) };
		if (!exportWorkingVolumeToHost(base.volumetricSource.samples)) return false;
	}
	else return false;
	base.collision.shape = vitru::CollisionProxy::Shape::Sphere;
	base.collision.radius = m_particleRadius;
	base.anchor.collision = base.collision;
	base.subLinks.clear(); // The working slots, not a previous save, are authoritative.
	base.schemaVersion = 1;
	base.refreshDerivedData();
	if (!base.validate() || !services.renderer || !services.renderer->loadParticleStaticAsset(base)) return false;
	m_subLinkPreviewBase = std::make_shared<const vitru::StaticParticleAsset>(std::move(base));
	m_particleRenderMode = ParticleRenderMode::Mesh;
	return true;
}

bool SingleParticleWorkspace::captureSubLinkPreviewAsset(vitru::StaticParticleAsset& asset) const {
	if (!subLinkPreviewActive() || !m_subLinkPreviewBase) return false;
	asset = *m_subLinkPreviewBase;
	return captureSubLinkAssembly(asset) && asset.validate();
}

bool SingleParticleWorkspace::captureSubLinkObjSnapshot(vitru::StaticParticleAsset& asset,
	std::array<vitru::SubLinkPreviewPose, vitru::kSubLinkSlotCount>& poses, bool& fillBase) const {
	if (!captureSubLinkPreviewAsset(asset)) return false;
	poses = m_subLinkPreviewPoses;
	fillBase = m_meshBoundMode == MeshBoundMode::Fill;
	return true;
}

void SingleParticleWorkspace::finishSubLinkPreviewSave(const vitru::StaticParticleAsset& asset, bool volumeRestored) {
	if (!subLinkPreviewActive()) return;
	// The save job has installed/reopened the canonical base, but the interactive
	// pose, selected slot and attachment resources should remain untouched.
	m_subLinkPreviewBase = std::make_shared<const vitru::StaticParticleAsset>(asset);
	m_nativeBaseEdited = false;
	m_authoringSource = AuthoringSource::LoadedStaticMesh;
	m_loadedStaticMeshHasEditableVolume = volumeRestored;
	if (!volumeRestored) {
		m_hasCommittedGeometry = false;
		m_committedVolumeReady = false;
	}
}

bool SingleParticleWorkspace::subLinkPreviewRowAvailable(int item) const {
	if (item == 0 || item == 7 || item == 8) return true;
	if (item >= 4 && item <= 6) return m_subLinkPreviewBase != nullptr;
	if (item < 1 || item > 3) return false;
	const auto& slot = m_subLinkSlots[m_selectedSubLink];
	if (!slot.enabled) return false;
	if (slot.jointType == SubLinkJointType::Slide) return item == 1;
	return slot.jointType == SubLinkJointType::Revolute && slot.axisLimits[item - 1].enabled;
}

void SingleParticleWorkspace::cyclePreviewSubLink(int direction) {
	if (!direction) return;
	const int step = direction < 0 ? -1 : 1;
	for (int i = 1; i <= kSubLinkSlotCount; ++i) {
		const int candidate = (m_selectedSubLink + i * step + kSubLinkSlotCount) % kSubLinkSlotCount;
		if (m_subLinkSlots[candidate].enabled) {
			m_selectedSubLink = candidate;
			break;
		}
	}
	m_subLinkPreviewMotionRow = 1;
	for (int row = 1; row <= 3; ++row) if (subLinkPreviewRowAvailable(row)) {
		m_subLinkPreviewMotionRow = row; break;
	}
}

void SingleParticleWorkspace::enterSubLinkPreview(WorkspaceServices& services) {
	m_subLinkPreviewPoses = {};
	m_subLinkPreviewGuides = true;
	m_subLinkEmitterPanel = false;
	m_subLinkLimitField = 0;
	m_subLinkNode = SubLinkNode::Preview;
	m_subLayer = SubLayer::SubLinkPreview;
	m_subLayerPanelOpen = true;
	m_activePanelItem = 0;
	// Keep the Node_0 selection if enabled; otherwise choose an enabled slot.
	if (!m_subLinkSlots[m_selectedSubLink].enabled) cyclePreviewSubLink(1);
	else {
		m_subLinkPreviewMotionRow = 1;
		for (int row = 1; row <= 3; ++row) if (subLinkPreviewRowAvailable(row)) {
			m_subLinkPreviewMotionRow = row; break;
		}
	}
	prepareSubLinkPreviewBase(services);
	updateCameraIntent(services);
	syncParticleRendering(services);
}

void SingleParticleWorkspace::leaveSubLinkPreview(bool toCollision, WorkspaceServices& services) {
	m_subLinkPreviewPoses = {};
	m_subLinkPreviewBase.reset();
	m_subLinkNode = SubLinkNode::Preview;
	m_subLayer = toCollision ? SubLayer::Reference : SubLayer::SubLinkEdit;
	m_subLayerPanelOpen = true;
	m_activePanelItem = 0;
	updateCameraIntent(services);
}

void SingleParticleWorkspace::adjustSubLinkPreviewItem(int item, int direction) {
	if (!direction || !subLinkPreviewRowAvailable(item)) return;
	if (item == 0) { cyclePreviewSubLink(direction); return; }
	if (item < 1 || item > 3) return;
	const int step = direction < 0 ? -1 : 1;
	const auto& slot = m_subLinkSlots[m_selectedSubLink];
	auto& pose = m_subLinkPreviewPoses[m_selectedSubLink];
	m_subLinkPreviewMotionRow = item;
	if (slot.jointType == SubLinkJointType::Slide) {
		pose.slide = std::round(pose.slide / kSubLinkOffsetStep + step) * kSubLinkOffsetStep;
	}
	else {
		float* axes[] = { &pose.rotationDegrees.x, &pose.rotationDegrees.y, &pose.rotationDegrees.z };
		// A one-degree jog is deliberate: the Node_2 increment edits the rest mesh, not joint motion.
		*axes[item - 1] += static_cast<float>(step);
	}
	pose = vitru::clampSubLinkPreviewPose(subLinkDefinition(m_selectedSubLink), pose);
}

void SingleParticleWorkspace::activateSubLinkPreviewItem(int item, WorkspaceServices& services) {
	if (!subLinkPreviewRowAvailable(item)) return;
	switch (item) {
	case 0: cyclePreviewSubLink(1); break;
	case 1: case 2: case 3: {
		auto& pose = m_subLinkPreviewPoses[m_selectedSubLink];
		if (m_subLinkSlots[m_selectedSubLink].jointType == SubLinkJointType::Slide) pose.slide = 0;
		else {
			float* axes[] = { &pose.rotationDegrees.x, &pose.rotationDegrees.y, &pose.rotationDegrees.z };
			*axes[item - 1] = 0;
		}
		m_subLinkPreviewMotionRow = item;
		break;
	}
	case 4: m_pendingHostRequest = HostRequest::SaveStaticParticle; break;
	case 5: m_pendingHostRequest = HostRequest::SaveStaticParticleAs; break;
	case 6: m_pendingHostRequest = HostRequest::ExportSubLinkObj; break;
	case 7: leaveSubLinkPreview(false, services); break;
	case 8: leaveSubLinkPreview(true, services); break;
	default: break;
	}
}

void SingleParticleWorkspace::enterSubLinkAuthoring(WorkspaceServices& services) {
	m_subLinkAuthoringStarted = true;
	m_subLinkEmitterPanel = false;
	m_subLinkLimitField = 0;
	m_subLayer = SubLayer::SubLinkEdit;
	m_subLinkNode = SubLinkNode::Preview;
	m_subLayerPanelOpen = true;
	m_activePanelItem = 0;
	updateCameraIntent(services);
}

void SingleParticleWorkspace::activateSubLinkPanelItem(int item, WorkspaceServices& services) {
	auto& slot = m_subLinkSlots[m_selectedSubLink];
	if (m_subLinkNode == SubLinkNode::JointOffset) {
		switch (item) {
		case 3: // E can also cycle the joint type, like other configuration rows.
			if (slot.enabled) {
				slot.jointType = cycleEnum(slot.jointType, static_cast<int>(SubLinkJointType::Count), 1);
				slot.jointCommitted = false;
			}
			break;
		case 4: // [6]: CONFIGURE MESH ATTACHMENT
			if (slot.enabled) {
				m_subLinkNode = SubLinkNode::MeshAttachment;
				m_subLayerPanelOpen = true;
				m_activePanelItem = 0;
				updateCameraIntent(services);
			}
			break;
		case 5: // [5]: PREVIEW SUB-LINK
			m_subLinkNode = SubLinkNode::Preview;
			m_subLayerPanelOpen = true;
			m_activePanelItem = 0;
			updateCameraIntent(services);
			break;
		default: break;
		}
		return;
	}
	if (m_subLinkNode == SubLinkNode::MeshAttachment) {
		switch (item) {
		case 3: // LOAD MESH
			if (slot.enabled) m_pendingHostRequest = HostRequest::LoadSubLinkMesh;
			break;
		case 4:
			slot.rotationIncrementIndex = (slot.rotationIncrementIndex + 1) % kSubLinkRotationStepCount;
			break;
		case 5:
			if (slot.enabled) {
				m_subLinkNode = SubLinkNode::ConfigureJoint;
				m_subLinkEmitterPanel = false;
				m_subLinkLimitField = 0;
				m_subLayerPanelOpen = true;
				m_activePanelItem = 0;
				updateCameraIntent(services);
			}
			break;
		case 6:
			m_subLinkNode = SubLinkNode::JointOffset;
			m_subLayerPanelOpen = true;
			m_activePanelItem = 0;
			updateCameraIntent(services);
			break;
		default: break;
		}
		return;
	}
	if (m_subLinkNode == SubLinkNode::ConfigureJoint) {
		activateSubLinkNode3Item(item, services);
		return;
	}
	if (m_subLinkNode != SubLinkNode::Preview) return;
	switch (item) {
	case 0:
		m_selectedSubLink = (m_selectedSubLink + 1) % kSubLinkSlotCount;
		break;
	case 1:
		if (!slot.enabled) {
			slot = SubLinkSlot{};
			slot.enabled = true;
		}
		break;
	case 2:
		slot = SubLinkSlot{};
		break;
	case 3:
		if (slot.enabled) {
			m_subLinkNode = SubLinkNode::JointOffset;
			m_subLayerPanelOpen = true;
			m_activePanelItem = 0;
			updateCameraIntent(services);
		}
		else std::printf("[SingleParticleWorkspace] Create selected SUB-LINK first.\n");
		break;
	case 4:
		enterSubLinkPreview(services);
		break;
	case 5:
		m_subLayer = SubLayer::ShapeEdit;
		m_subLayerPanelOpen = true;
		m_activePanelItem = 0;
		updateCameraIntent(services);
		break;
	default: break;
	}
}

void SingleParticleWorkspace::enterMarchingCubes(WorkspaceServices& services) {
	m_meshPreviewError.clear();
	if (!extractMarchingCubesMesh()) {
		// Keep the current volume editable and explain the failure even with TAB hidden.
		if (!m_marchingCubes || !m_dWorkingVolume)
			m_meshPreviewError = "MC unavailable. Check CAD initialization in the console.";
		else if (m_marchingCubes->getActiveVoxelCount() == 0)
			m_meshPreviewError = "No surface found. Choose Edit Object and check the shape and offset.";
		else
			m_meshPreviewError = "Mesh extraction failed. Check the console for details.";
		return;
	}
	m_subLayer = SubLayer::MarchingCubes;
	m_subLayerPanelOpen = true;
	m_activePanelItem = 0;
	updateCameraIntent(services);
}

bool SingleParticleWorkspace::prepareMarchingCubesExport() {
	return m_marchingCubes &&
		(m_marchingCubes->hasTriangleData() || extractMarchingCubesMesh());
}

void SingleParticleWorkspace::activateExportedMeshRender() {
	m_particleRenderMode = ParticleRenderMode::Mesh;
	if (m_services) syncParticleRendering(*m_services);
}

void SingleParticleWorkspace::returnFromMarchingCubesToPreview() {
	m_subLayer = SubLayer::VolumeRender;
	m_assemblyNode = AssemblyNode::Preview;
	m_subLayerPanelOpen = true;
	m_activePanelItem = 0;
}

void SingleParticleWorkspace::returnFromMarchingCubesToReference() {
	m_subLayer = SubLayer::Reference;
	m_assemblyNode = AssemblyNode::Preview;
	m_subLayerPanelOpen = false;
	m_activePanelItem = 0;
	m_selectedParticle = false;
	m_hoverValid = false;
	m_hoverX = 0.0f;
	m_hoverY = 0.0f;
	m_workplaneSlice = 0;
}

bool SingleParticleWorkspace::trySelectParticle(int, int) {
	const bool sliceNearOrigin = std::abs(m_workplaneSlice) <= 1;
	const float pickRadius = 0.35f;
	const bool hoverNearOrigin = m_hoverValid &&
		(m_hoverX * m_hoverX + m_hoverY * m_hoverY) <= pickRadius * pickRadius;
	if (sliceNearOrigin && hoverNearOrigin) {
		m_selectedParticle = true;
		m_selectionArmed = true;
		m_subLayerPanelOpen = false;
		m_activePanelItem = 0;
	}
	return true;
}

void SingleParticleWorkspace::updateHover(int x, int y) {
	const int width = m_lastFrame.viewportWidth;
	const int height = m_lastFrame.viewportHeight;
	if (width <= 0 || height <= 0) return;
	const float nx = 2.0f * static_cast<float>(x) / static_cast<float>(width) - 1.0f;
	const float ny = 1.0f - 2.0f * static_cast<float>(y) / static_cast<float>(height);
	m_hoverX = nx * 2.0f;
	m_hoverY = ny * 2.0f;
	m_hoverValid = true;
}

bool SingleParticleWorkspace::initializeCadResources() {
	const std::size_t bytes =
		static_cast<std::size_t>(m_volumeSize.x) *
		static_cast<std::size_t>(m_volumeSize.y) *
		static_cast<std::size_t>(m_volumeSize.z) * sizeof(float);

	if (bytes == 0u) return false;

	auto allocateVolume = [bytes](float*& pointer) {
		if (pointer) return;
		allocateArray(reinterpret_cast<void**>(&pointer), bytes);
	};

	allocateVolume(m_dWorkingVolume);
	allocateVolume(m_dBaseVolume);
	allocateVolume(m_dBrushVolume);
	allocateVolume(m_dMirrorBrushVolume);

	if (!m_dWorkingVolume || !m_dBaseVolume ||
		!m_dBrushVolume || !m_dMirrorBrushVolume) return false;

	clearVolumeKernelLauncher(m_dWorkingVolume, m_volumeSize, 1.0e6f);
	clearVolumeKernelLauncher(m_dBaseVolume, m_volumeSize, 1.0e6f);
	clearVolumeKernelLauncher(m_dBrushVolume, m_volumeSize, 1.0e6f);
	clearVolumeKernelLauncher(m_dMirrorBrushVolume, m_volumeSize, 1.0e6f);
	threadSync();

	m_committedVolumeReady = true;
	m_hasCommittedGeometry = false;
	m_volumeDirty = true;

	if (!initializeSPVolumeBoundarySensor()) return false;

	m_marchingCubes = std::make_unique<MarchingCubes>();
	if (!m_marchingCubes->init(m_volumeSize)) {
		m_marchingCubes.reset();
		return false;
	}

	std::printf(
		"[SingleParticleWorkspace] CAD resources ready: %d x %d x %d.\n",
		m_volumeSize.x, m_volumeSize.y, m_volumeSize.z);
	return true;
}

void SingleParticleWorkspace::releaseCadResources() {
	releasePixelBuffer();
	releaseSPVolumeBoundarySensor();

	if (m_marchingCubes) {
		m_marchingCubes->shutdown();
		m_marchingCubes.reset();
	}

	auto releaseVolume = [](float*& pointer) {
		if (!pointer) return;
		freeArray(pointer);
		pointer = nullptr;
	};

	releaseVolume(m_dWorkingVolume);
	releaseVolume(m_dBaseVolume);
	releaseVolume(m_dBrushVolume);
	releaseVolume(m_dMirrorBrushVolume);
}

bool SingleParticleWorkspace::initializePixelBuffer(int width, int height) {
	if (width <= 0 || height <= 0 || !m_renderer) return false;
	const bool depth = showingReference();
	if (m_pbo && m_tex && m_cudaPboResource && m_pboWidth == width && m_pboHeight == height &&
		(!depth || m_pboHasDepth)) return true;

	releasePixelBuffer();

	glGenBuffers(1, &m_pbo);
	glBindBuffer(GL_PIXEL_UNPACK_BUFFER, m_pbo);
	glBufferData(
		GL_PIXEL_UNPACK_BUFFER,
		static_cast<std::size_t>(width) *
		static_cast<std::size_t>(height) * (sizeof(uchar4) + (depth ? sizeof(float) : 0u)),
		nullptr,
		GL_STREAM_DRAW);
	glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);

	glGenTextures(1, &m_tex);
	glBindTexture(GL_TEXTURE_2D, m_tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glBindTexture(GL_TEXTURE_2D, 0);

	registerGLBufferObject(m_pbo, &m_cudaPboResource);
	m_cudaPboResourceSlot = &m_cudaPboResource;
	m_renderer->attachPixelBuffer(m_pbo);
	m_renderer->attachTexture(m_tex);
	m_pboHasDepth = depth;
	m_pboWidth = width;
	m_pboHeight = height;
	return m_cudaPboResource != nullptr;
}

void SingleParticleWorkspace::releasePixelBuffer() {
	if (m_cudaPboResource) {
		unregisterGLBufferObject(m_cudaPboResource);
		m_cudaPboResource = nullptr;
	}
	if (m_pbo) {
		glDeleteBuffers(1, &m_pbo);
		m_pbo = 0;
	}
	if (m_tex) {
		glDeleteTextures(1, &m_tex);
		m_tex = 0;
	}
	if (m_renderer) {
		m_renderer->attachPixelBuffer(0);
		m_renderer->attachTexture(0);
	}
	m_pboHasDepth = false;
	m_pboWidth = 0;
	m_pboHeight = 0;
}

bool SingleParticleWorkspace::extractMarchingCubesMesh() {
	if (!m_marchingCubes || !m_dWorkingVolume) return false;
	if (m_volumeDirty) regenerateSPVolumeField(*this);
	m_marchingCubes->extract(m_dWorkingVolume, 0.0f);
	return m_marchingCubes->hasTriangleData();
}

WorkspacePresentation SingleParticleWorkspace::buildPresentation() const {
	if (!m_services || !m_services->arbiter) return WorkspacePresentation{};
	if (m_services->arbiter->isDomainSelection()) return buildLayer1Presentation();
	if (m_services->arbiter->isWorkspaceConfiguration()) return buildLayer2Presentation();
	return buildLayer3Presentation();
}

WorkspaceMenuPresentation SingleParticleWorkspace::buildMenu() const {
	WorkspaceMenuPresentation menu;
	const auto add = [&](const std::string& label, int command, bool enabled = true) {
		menu.items.push_back({ label, command, enabled });
	};
	const auto divider = [&]() {
		add("=========================================", 0, false);
	};
	const auto selected = [](const char* label, bool active) {
		return std::string(active ? "* " : "  ") + label +
			(active ? " { SELECTED }" : "");
	};

	if (!m_services || !m_services->arbiter ||
		!m_services->arbiter->isActiveWorkspace()) return menu;

	if (m_subLayer == SubLayer::Reference) {
		add("- Sub-Layer 0: Particle Selection / Collision Setup", 0, false);
		divider();
		add(m_selectedParticle ? "* Deselect particle"
			: m_selectionArmed ? "* Cancel particle selection"
			: "* Arm particle selection", MenuPrimary);
		divider();
		add("Collision Proxy:", 0, false);
		static const char* collision[] = {
			"Sphere", "Block", "Capsule", "Cone", "Deformable Sphere"
		};
		for (int i = 0; i < 5; ++i) {
			const bool active = static_cast<int>(m_collisionShape) == i;
			std::string label = selected(collision[i], active);
			label += i == 0 ? " { OPERATIONAL }" : " { RESERVED }";
			add(label, MenuCollisionBase + i);
		}
		divider();
		add("Static Particle Asset:", 0, false);
		add("* Load Static Particle", MenuLoad);
		add("* Save Active Particle", MenuSaveAs);
		divider();
		add("Next Sub-Layer:", 0, false);
		add(m_selectedParticle ? "* Rendering Setup"
			: "- Rendering Setup { SELECT PARTICLE FIRST }",
			MenuToShape, m_selectedParticle);
		divider();
		add("* Return to Layer 2", MenuBack);
	}
	else if (m_subLayer == SubLayer::ShapeEdit) {
		add("- Sub-Layer 1: Rendering Setup", 0, false);
		divider();
		add("Render Source:", 0, false);
		add(selected("Particle", m_particleRenderMode == ParticleRenderMode::Default),
			MenuRenderSourceBase);
		add(selected("Mesh", m_particleRenderMode == ParticleRenderMode::Mesh),
			MenuRenderSourceBase + 1);
		divider();
		add("Mesh Bound:", 0, false);
		add(selected("Default", m_meshBoundMode == MeshBoundMode::Default),
			MenuMeshBoundBase);
		add(selected("Fill", m_meshBoundMode == MeshBoundMode::Fill),
			MenuMeshBoundBase + 1);
		divider();
		add("Display Mode:", 0, false);
		add(selected("Render", m_displayMode == DisplayMode::Render), MenuDisplayBase);
		add(selected("Render + Collision",
			m_displayMode == DisplayMode::RenderAndCollision), MenuDisplayBase + 1);
		add(selected("Wireframe", m_displayMode == DisplayMode::Wireframe),
			MenuDisplayBase + 2);
		divider();
		add("Render Cage:", 0, false);
		add(selected("On", m_renderCageVisible), MenuCageBase + 1);
		add(selected("Off", !m_renderCageVisible), MenuCageBase);
		divider();
		add("* Mesh / Volume Preview and Edit", MenuToVolume);
		add("* Sub-Link Preview and Edit", MenuToSubLink);
		add("* Return to Collision Setup", MenuToReference);
	}
	else if (m_subLayer == SubLayer::SubLinkEdit) {
		if (m_subLinkNode == SubLinkNode::JointOffset) {
			add("- Sub-Layer 2: SUB-LINK Node 1", 0, false);
			divider();
			add("Select Joint Type:", 0, false);
			const auto type = m_subLinkSlots[m_selectedSubLink].jointType;
			for (int i = 0; i < static_cast<int>(SubLinkJointType::Count); ++i) {
				const auto candidate = static_cast<SubLinkJointType>(i);
				const std::string label = std::string(candidate == type ? "* " : "  ") + subLinkJointTypeName(candidate);
				add(label, MenuSubLinkJointTypeBase + i);
			}
			divider();
			add("Next/Prev SUB-LINK Node:", 0, false);
			add("  Configure Mesh", MenuSubLinkConfigureMesh);
			add("  Edit SUB-LINK", MenuSubLinkPreview);
			return menu;
		}
		if (m_subLinkNode == SubLinkNode::MeshAttachment) {
			add("- Sub-Layer 2: SUB-LINK Node 2", 0, false);
			divider();
			add("Edit Mesh Scale:", 0, false);
			add("  Scale whole Object", MenuSubLinkScaleWhole);
			add("  Reset Scale", MenuSubLinkResetScale);
			divider();
			add("Edit Mesh Rotation:", 0, false);
			const auto axis = m_subLinkSlots[m_selectedSubLink].meshRotationAxis;
			add(axis == ObjectRotationMode::Pitch ? "* Pitch" : "  Pitch", MenuSubLinkPitch);
			add(axis == ObjectRotationMode::Yaw ? "* Yaw" : "  Yaw", MenuSubLinkYaw);
			add(axis == ObjectRotationMode::Roll ? "* Roll" : "  Roll", MenuSubLinkRoll);
			add("  Reset Rotation", MenuSubLinkResetRotation);
			divider();
			add("Next/Prev SUB-LINK Node:", 0, false);
			add("  Configure Joint Node", MenuSubLinkConfigureJoint);
			add("  Edit SUB-LINK Node Offset", MenuSubLinkJointOffset);
			return menu;
		}
		if (m_subLinkNode == SubLinkNode::ConfigureJoint) {
			const auto& slot = m_subLinkSlots[m_selectedSubLink];
			add(m_subLinkEmitterPanel ? "- Sub-Layer 2: SUB-LINK Node 3 / Emitter" : "- Sub-Layer 2: SUB-LINK Node 3", 0, false);
			divider();
			if (m_subLinkEmitterPanel) {
				add("Select EMITTER:", 0, false);
				for (int i = 0; i < kSubLinkEmitterCount; ++i) {
					const auto& emitter = slot.emitters[i];
					std::string label = std::string(i == slot.selectedEmitter ? "* " : "  ") +
						subLinkEmitterName(i) + (emitter.enabled ? std::string(" [") +
						subLinkEmitterTypeName(emitter.type) + "]" : " [EMPTY]");
					add(label, MenuSubLinkEmitterSlotBase + i);
				}
				divider();
				const bool enabled = slot.emitters[slot.selectedEmitter].enabled;
				add("Configure Selected EMITTER:", 0, false);
				add("  Create EMITTER", MenuSubLinkCreateEmitter, !enabled);
				add("  Delete EMITTER", MenuSubLinkDeleteEmitter, enabled);
				add("  Edit Emitter Offset", MenuSubLinkEmitterEditOffset, enabled);
				add("  Edit Emitter Direction", MenuSubLinkEmitterEditDirection, enabled);
				divider();
				add("Emitter Type:", 0, false);
				for (int i = 0; i < static_cast<int>(SubLinkEmitterType::Count); ++i) {
					const auto type = static_cast<SubLinkEmitterType>(i);
					const bool allowed = canSetSubLinkEmitterType(type);
					const std::string name = std::string(enabled && slot.emitters[slot.selectedEmitter].type == type ? "* " : "  ") +
						subLinkEmitterTypeName(type) + (enabled && !allowed ? " [IN USE]" : "");
					add(name, MenuSubLinkEmitterTypeBase + i, allowed);
				}
				divider();
				add("  Return to Joint Configuration", MenuSubLinkReturnJoint);
			}
			else {
				if (slot.jointType != SubLinkJointType::None) {
					add("Edit Joint Limits:", 0, false);
					if (slot.jointType == SubLinkJointType::Revolute) {
						add("  Pitch", MenuSubLinkEditPitchLimit);
						add("  Yaw", MenuSubLinkEditYawLimit);
						add("  Roll", MenuSubLinkEditRollLimit);
					} else add("  Slide", MenuSubLinkEditSlideLimit);
					divider();
				}
				add("Emitter Configuration:", 0, false);
				add("  Configure Emitter Nodes", MenuSubLinkOpenEmitters);
				divider();
				add("Edit Base:", 0, false);
				add(slot.jointCommitted ? "* Commit To Base [READY]" : "* Commit To Base", MenuSubLinkCommitJoint);
				divider();
				add("Next/Prev SUB-LINK Node:", 0, false);
				add("  Edit SUB-LINK", MenuSubLinkReturnPreview);
				add("  Configure Mesh", MenuSubLinkReturnMesh);
			}
			return menu;
		}
		add("- Sub-Layer 2: SUB-LINK Node 0", 0, false);
		divider();
		add("Select SUB-LINK:", 0, false);
		for (int i = 0; i < kSubLinkSlotCount; ++i) {
			std::string label = std::string(i == m_selectedSubLink ? "* " : "  ") +
				subLinkName(i) + (m_subLinkSlots[i].enabled ? " [ENABLED]" : " [NONE]");
			add(label, MenuSubLinkSlotBase + i);
		}
		divider();
		add("Configure Selected SUB-LINK:", 0, false);
		add("  Create SUB-LINK", MenuCreateSubLink);
		add("  Delete SUB-LINK", MenuDeleteSubLink);
		divider();
		add("Next SUB-LINK Node:", 0, false);
		add("  Edit SUB-LINK Node Offset", MenuEditSubLink, m_subLinkSlots[m_selectedSubLink].enabled);
		divider();
		add("Next/Previous Sub-Layer:", 0, false);
		add("  Preview/Save SUB-LINK Assembly", MenuSubLinkFinalPreview);
		add("  Render Setup", MenuSubLinkBackToRender);
		return menu; // EuclidEngine appends divider and Quit (esc).
	}
	else if (subLinkPreviewActive()) {
		add("- Sub-Layer 3: SUB-LINK PREVIEW", 0, false);
		divider();
		add("Select SUB-LINK:", 0, false);
		bool any = false;
		for (int i = 0; i < kSubLinkSlotCount; ++i) {
			if (!m_subLinkSlots[i].enabled) continue;
			any = true;
			add(std::string(i == m_selectedSubLink ? "* " : "  ") + subLinkName(i), MenuSubLinkSlotBase + i);
		}
		if (!any) add("  NONE", 0, false);
		divider();
		add("Preview Joint (A/D):", 0, false);
		const auto& slot = m_subLinkSlots[m_selectedSubLink];
		const char* axes[] = { slot.jointType == SubLinkJointType::Slide ? "Slide" : "Pitch", "Yaw", "Roll" };
		bool movable = false;
		for (int row = 1; row <= 3; ++row) if (subLinkPreviewRowAvailable(row)) {
			movable = true;
			add(std::string(row == m_subLinkPreviewMotionRow ? "* " : "  ") + axes[row - 1], MenuSubLinkPreviewAxisBase + row - 1);
		}
		if (!movable) add("  NONE", 0, false);
		add("  Reset Selected Joint", MenuSubLinkPreviewReset, slot.enabled);
		add("  Reset All Joints", MenuSubLinkPreviewResetAll, any);
		add(m_subLinkPreviewGuides ? "* Joint/Emitter Guides [ON]" : "  Joint/Emitter Guides [OFF]", MenuSubLinkPreviewGuides);
		divider();
		add("Save SUB-LINK:", 0, false);
		add("  Save Static Particle Sub-Link", MenuSave, m_subLinkPreviewBase != nullptr);
		add("  Save Static Particle Sub-Link As", MenuSaveAs, m_subLinkPreviewBase != nullptr);
		add("  Export .OBJ", MenuExportObj, m_subLinkPreviewBase != nullptr);
		divider();
		add("  To Sub-Layer_2", MenuSubLinkBackToEdit);
		add("  Return to Sub-Layer_0", MenuToReference);
	}
	else if (m_subLayer == SubLayer::MarchingCubes) {
		add("- Sub-Layer 3: Marching Cubes", 0, false);
		divider();
		add("Output:", 0, false);
		add("* Save Static Particle", MenuSave);
		add("* Save Static Particle As", MenuSaveAs);
		add("* Export .OBJ", MenuExportObj);
		divider();
		add("Previous Sub-Layer:", 0, false);
		add("* Sub-Layer 2: Assembly Nodes", MenuToVolume);
		divider();
		add("Next Sub-Layer:", 0, false);
		add("* Sub-Layer 0: Simulation Run", MenuToReference);
	}
	else {
		const bool injection = hasInjectionVoxelSelected();
		const bool editingBrush = injection && isEditingInjectionVoxel1();

		if (m_assemblyNode == AssemblyNode::Preview) {
			if (m_compareStage != CompareStage::Idle) {
				add("- Compare / Preview Models", 0, false);
				add("* Back (Q)", MenuBack);
				return menu;
			}
			add("- Sub-Layer 2: Preview Object", 0, false);
			divider();
			add("Next Assembly Node:", 0, false);
			add("* Edit Object", MenuToEdit);
			divider();
			add("To Sub-Layer 3:", 0, false);
			add("* Run MC mode", MenuRunMarchingCubes);
		}
		else if (m_assemblyNode == AssemblyNode::EditObject) {
			add(!injection ? "- Sub-Layer 2: Edit Object"
				: editingBrush ? "- Sub-Layer 2: Edit Brush Object"
				: "- Sub-Layer 2: Edit Anchor Object", 0, false);
			divider();
			add("Procedural Primitive:", 0, false);
			static const char* primitives[] = {
				"BASE", "SPHERE", "TORUS", "BLOCK", "CYLINDER",
				"CONE", "CAPSULE", "WEDGE", "DELTA_WING", "FRUSTUM"
			};
			for (int i = 0; i < 10; ++i)
				add(std::string(static_cast<int>(getResolvedVolumePrimitiveSelection()) == i
					? "* " : "  ") + primitives[i], MenuPrimitiveBase + i);
			divider();
			add("Edit Object Shape:", 0, false);
			add(selected("Scale whole object",
				m_objectTransformMode == ObjectTransformMode::Scale &&
				m_objectEditMode == ObjectEditMode::ScaleWhole), MenuScaleModeBase);
			add(selected("Scale z-axis",
				m_objectTransformMode == ObjectTransformMode::Scale &&
				m_objectEditMode == ObjectEditMode::ScaleZ), MenuScaleModeBase + 1);
			add(selected("Scale y-axis",
				m_objectTransformMode == ObjectTransformMode::Scale &&
				m_objectEditMode == ObjectEditMode::ScaleY), MenuScaleModeBase + 2);
			add(selected("Scale x-axis",
				m_objectTransformMode == ObjectTransformMode::Scale &&
				m_objectEditMode == ObjectEditMode::ScaleX), MenuScaleModeBase + 3);
			if (!injection) add("* Reset Scale", MenuResetScale);
			divider();
			add("Edit Object Rotation:", 0, false);
			add(selected("Pitch",
				m_objectTransformMode == ObjectTransformMode::Rotation &&
				m_objectRotationMode == ObjectRotationMode::Pitch),
				MenuRotationModeBase);
			add(selected("Yaw",
				m_objectTransformMode == ObjectTransformMode::Rotation &&
				m_objectRotationMode == ObjectRotationMode::Yaw),
				MenuRotationModeBase + 1);
			add(selected("Roll",
				m_objectTransformMode == ObjectTransformMode::Rotation &&
				m_objectRotationMode == ObjectRotationMode::Roll),
				MenuRotationModeBase + 2);
			add("* Reset Rotation", MenuResetRotation);
			if (editingBrush) {
				divider();
				add("Mirror Injection:", 0, false);
				add(selected("Mirror { NONE }", m_mirrorMode == MirrorMode::None),
					MenuMirrorBase);
				add(selected("Mirror { ON }", m_mirrorMode == MirrorMode::On),
					MenuMirrorBase + 1);
				divider();
				add("Commit Brush Base:", 0, false);
				add("* Commit Brush", MenuCommitBrushBase);
			}
			divider();
			add("Next Assembly Node:", 0, false);
			add("* Offset Object", MenuToOffset);
			divider();
			add("Previous Assembly Node:", 0, false);
			add("* Preview Object", MenuToPreview);
		}
		else if (m_assemblyNode == AssemblyNode::OffsetObject) {
			add(editingBrush ? "- Sub-Layer 2: Offset Brush Object"
				: injection ? "- Sub-Layer 2: Offset Anchor Object"
				: "- Sub-Layer 2: Offset Object", 0, false);
			divider();
			add("Edit Object Offset:", 0, false);
			add(selected("Offset z-vector", m_offsetVector == OffsetVector::Z),
				MenuOffsetAxisBase + 2);
			add(selected("Offset y-vector", m_offsetVector == OffsetVector::Y),
				MenuOffsetAxisBase + 1);
			add(selected("Offset x-vector", m_offsetVector == OffsetVector::X),
				MenuOffsetAxisBase);
			add("* Reset Offset", MenuResetOffset);
			if (editingBrush) {
				divider();
				add("Toggle Injection Brush:", 0, false);
				add(std::string("* Injection Brush { ") +
					(m_injectionMode == InjectionMode::Cut ? "CUT" : "FUSE") + " }",
					MenuToggleInjectionMode);
			}
			else {
				divider();
				add("Next Assembly Node:", 0, false);
				std::string applyLabel;
				if (canApplyVolumeToBase()) applyLabel = "* Apply to Base { READY }";
				else if (m_volumeBoundarySensorReady)
					applyLabel = "- Apply to Base { BLOCKED: " +
						std::to_string(m_volumeBoundaryUnsafeCount) + " PATCHES }";
				else applyLabel = "- Apply to Base { CHECKING }";
				add(applyLabel, MenuToApply, canApplyVolumeToBase());
				divider();
				add("Previous Assembly Node:", 0, false);
				add("* Edit Object", MenuToEdit);
			}
		}
		else {
			add("- Sub-Layer 2: Apply to Base", 0, false);
			divider();
			add("Edit Base Vector:", 0, false);
			add("* Commit New Base Vector", MenuCommit);
			divider();
			add("Next Assembly Node:", 0, false);
			add("* Preview Object", MenuToPreview);
			divider();
			add("Previous Assembly Node:", 0, false);
			add("* Offset Object", MenuToOffset);
		}
	}

	divider();
	add("* Back (Q)", MenuBack);
	return menu;
}

bool SingleParticleWorkspace::handleMenuCommand(
	int command,
	WorkspaceServices& services) {
	if (m_compareStage != CompareStage::Idle && command != MenuBack && command != MenuTogglePanel)
		return false;
	const bool volume = m_subLayer == SubLayer::VolumeRender;
	const bool injection = hasInjectionVoxelSelected();
	const bool editingBrush = injection && isEditingInjectionVoxel1();

	if (command == MenuPrimary && m_subLayer == SubLayer::Reference)
		return handleInput({ WorkspaceInputAction::Activate }, services);
	if (command == MenuTogglePanel)
		return handleInput({ WorkspaceInputAction::Toggle }, services);
	if (command == MenuBack)
		return handleInput({ WorkspaceInputAction::Back }, services);

	if (subLinkPreviewActive()) {
		if (command >= MenuSubLinkSlotBase && command < MenuSubLinkSlotBase + kSubLinkSlotCount) {
			const int slot = command - MenuSubLinkSlotBase;
			if (!m_subLinkSlots[slot].enabled) return false;
			m_selectedSubLink = slot;
			m_activePanelItem = 0;
			m_subLinkPreviewMotionRow = 1;
			for (int row = 1; row <= 3; ++row) if (subLinkPreviewRowAvailable(row)) {
				m_subLinkPreviewMotionRow = row; break;
			}
		}
		else if (command >= MenuSubLinkPreviewAxisBase && command < MenuSubLinkPreviewAxisBase + 3) {
			const int row = command - MenuSubLinkPreviewAxisBase + 1;
			if (!subLinkPreviewRowAvailable(row)) return false;
			m_subLinkPreviewMotionRow = row;
			m_activePanelItem = row;
		}
		else if (command == MenuSubLinkPreviewReset) m_subLinkPreviewPoses[m_selectedSubLink] = {};
		else if (command == MenuSubLinkPreviewResetAll) m_subLinkPreviewPoses = {};
		else if (command == MenuSubLinkPreviewGuides) m_subLinkPreviewGuides = !m_subLinkPreviewGuides;
		else if (command == MenuSave) activateSubLinkPreviewItem(4, services);
		else if (command == MenuSaveAs) activateSubLinkPreviewItem(5, services);
		else if (command == MenuExportObj) activateSubLinkPreviewItem(6, services);
		else if (command == MenuSubLinkBackToEdit) leaveSubLinkPreview(false, services);
		else if (command == MenuToReference) leaveSubLinkPreview(true, services);
		else return false;
		return true;
	}
	if (command == MenuLoad && m_subLayer == SubLayer::Reference)
		m_pendingHostRequest = HostRequest::LoadStaticParticle;
	else if (command == MenuSave && m_subLayer == SubLayer::MarchingCubes)
		m_pendingHostRequest = HostRequest::SaveStaticParticle;
	else if (command == MenuSaveAs &&
		(m_subLayer == SubLayer::Reference || m_subLayer == SubLayer::MarchingCubes))
		m_pendingHostRequest = HostRequest::SaveStaticParticleAs;
	else if (command == MenuExportObj && m_subLayer == SubLayer::MarchingCubes)
		m_pendingHostRequest = HostRequest::ExportObj;
	else if (command >= MenuCollisionBase && command < MenuCollisionBase + 5 &&
		m_subLayer == SubLayer::Reference)
		m_collisionShape = static_cast<CollisionShape>(command - MenuCollisionBase);
	else if (command >= MenuRenderSourceBase && command < MenuRenderSourceBase + 2 &&
		m_subLayer == SubLayer::ShapeEdit)
		m_particleRenderMode = static_cast<ParticleRenderMode>(command - MenuRenderSourceBase);
	else if (command >= MenuMeshBoundBase && command < MenuMeshBoundBase + 2 &&
		m_subLayer == SubLayer::ShapeEdit)
		m_meshBoundMode = static_cast<MeshBoundMode>(command - MenuMeshBoundBase);
	else if (command >= MenuDisplayBase && command < MenuDisplayBase + 3 &&
		m_subLayer == SubLayer::ShapeEdit)
		m_displayMode = static_cast<DisplayMode>(command - MenuDisplayBase);
	else if (command >= MenuCageBase && command < MenuCageBase + 2 &&
		m_subLayer == SubLayer::ShapeEdit)
		m_renderCageVisible = command != MenuCageBase;
	else if (command == MenuToReference &&
		(m_subLayer == SubLayer::ShapeEdit || m_subLayer == SubLayer::MarchingCubes)) {
		if (m_subLayer == SubLayer::MarchingCubes)
			returnFromMarchingCubesToReference();
		else {
			m_subLayer = SubLayer::Reference;
			m_assemblyNode = AssemblyNode::Preview;
			m_subLayerPanelOpen = true;
			m_activePanelItem = 0;
		}
	}
	else if (command == MenuToShape && m_subLayer == SubLayer::Reference &&
		m_selectedParticle) {
		m_subLayer = SubLayer::ShapeEdit;
		m_subLayerPanelOpen = true;
		m_activePanelItem = 0;
	}
	else if (command == MenuToSubLink && m_subLayer == SubLayer::ShapeEdit && m_selectedParticle) {
		enterSubLinkAuthoring(services);
	}
	else if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode == SubLinkNode::Preview &&
		command >= MenuSubLinkSlotBase && command < MenuSubLinkSlotBase + kSubLinkSlotCount) {
		m_selectedSubLink = command - MenuSubLinkSlotBase;
	}
	else if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode == SubLinkNode::Preview && command == MenuCreateSubLink) {
		activateSubLinkPanelItem(1, services);
	}
	else if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode == SubLinkNode::Preview && command == MenuDeleteSubLink) {
		activateSubLinkPanelItem(2, services);
	}
	else if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode == SubLinkNode::Preview &&
		(command == MenuSubLinkFinalPreview || command == MenuSubLinkBackToRender)) {
		activateSubLinkPanelItem(command == MenuSubLinkFinalPreview ? 4 : 5, services);
	}
	else if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode == SubLinkNode::Preview && command == MenuEditSubLink) {
		activateSubLinkPanelItem(3, services);
	}
	else if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode == SubLinkNode::JointOffset &&
		command >= MenuSubLinkJointTypeBase && command < MenuSubLinkJointTypeBase + static_cast<int>(SubLinkJointType::Count)) {
		m_subLinkSlots[m_selectedSubLink].jointType = static_cast<SubLinkJointType>(command - MenuSubLinkJointTypeBase);
		m_subLinkSlots[m_selectedSubLink].jointCommitted = false;
	}
	else if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode == SubLinkNode::JointOffset && command == MenuSubLinkConfigureMesh) {
		activateSubLinkPanelItem(4, services);
	}
	else if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode == SubLinkNode::JointOffset && command == MenuSubLinkPreview) {
		activateSubLinkPanelItem(5, services);
	}
	else if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode == SubLinkNode::MeshAttachment &&
		command >= MenuSubLinkScaleWhole && command <= MenuSubLinkJointOffset) {
		auto& slot = m_subLinkSlots[m_selectedSubLink];
		switch (command) {
		case MenuSubLinkScaleWhole: break; // W/S always edits uniform scale in Node_2.
		case MenuSubLinkResetScale: slot.meshScale = 1.0f; slot.jointCommitted = false; break;
		case MenuSubLinkPitch: slot.meshRotationAxis = ObjectRotationMode::Pitch; break;
		case MenuSubLinkYaw: slot.meshRotationAxis = ObjectRotationMode::Yaw; break;
		case MenuSubLinkRoll: slot.meshRotationAxis = ObjectRotationMode::Roll; break;
		case MenuSubLinkResetRotation: slot.meshRotationDeg = make_float3(0, 0, 0); slot.jointCommitted = false; break;
		case MenuSubLinkConfigureJoint: activateSubLinkPanelItem(5, services); break;
		case MenuSubLinkJointOffset: activateSubLinkPanelItem(6, services); break;
		default: break;
		}
	}
	else if (m_subLayer == SubLayer::SubLinkEdit && m_subLinkNode == SubLinkNode::ConfigureJoint) {
		auto& slot = m_subLinkSlots[m_selectedSubLink];
		if (command == MenuBack || command == MenuTogglePanel) return false; // handled above
		if (m_subLinkEmitterPanel) {
			if (command >= MenuSubLinkEmitterSlotBase && command < MenuSubLinkEmitterSlotBase + kSubLinkEmitterCount)
				slot.selectedEmitter = command - MenuSubLinkEmitterSlotBase;
			else if (command == MenuSubLinkCreateEmitter) activateSubLinkNode3Item(1, services);
			else if (command == MenuSubLinkDeleteEmitter) activateSubLinkNode3Item(2, services);
			else if (command == MenuSubLinkReturnJoint) activateSubLinkNode3Item(9, services);
			else if (command >= MenuSubLinkEmitterTypeBase &&
				command < MenuSubLinkEmitterTypeBase + static_cast<int>(SubLinkEmitterType::Count)) {
				const auto type = static_cast<SubLinkEmitterType>(command - MenuSubLinkEmitterTypeBase);
				if (!canSetSubLinkEmitterType(type)) return false;
				setSubLinkEmitterType(type);
			}
			else if (command == MenuSubLinkEmitterEditOffset || command == MenuSubLinkEmitterEditDirection) {
				if (!slot.emitters[slot.selectedEmitter].enabled) return false;
				m_subLayerPanelOpen = true;
				m_activePanelItem = command == MenuSubLinkEmitterEditOffset ? 3 : 6;
			}
			else return false;
		}
		else {
			const int rows = subLinkJointLimitRowCount();
			if (command == MenuSubLinkOpenEmitters) activateSubLinkNode3Item(rows, services);
			else if (command == MenuSubLinkCommitJoint) activateSubLinkNode3Item(rows + 1, services);
			else if (command == MenuSubLinkReturnPreview) activateSubLinkNode3Item(rows + 2, services);
			else if (command == MenuSubLinkReturnMesh) activateSubLinkNode3Item(rows + 3, services);
			else if ((rows == 3 && command >= MenuSubLinkEditPitchLimit && command <= MenuSubLinkEditRollLimit) ||
				(rows == 1 && command == MenuSubLinkEditSlideLimit)) {
				m_subLayerPanelOpen = true;
				m_activePanelItem = rows == 1 ? 0 : command - MenuSubLinkEditPitchLimit;
				m_subLinkLimitField = 0;
			}
			else return false;
		}
	}
	else if (command == MenuToVolume &&
		(m_subLayer == SubLayer::ShapeEdit || m_subLayer == SubLayer::MarchingCubes)) {
		if (m_subLayer == SubLayer::MarchingCubes)
			returnFromMarchingCubesToPreview();
		else {
			m_subLayer = SubLayer::VolumeRender;
			m_assemblyNode = AssemblyNode::Preview;
			m_subLayerPanelOpen = true;
			m_activePanelItem = 0;
			markVolumeDirty();
		}
	}
	else if (command == MenuRunMarchingCubes && volume &&
		m_assemblyNode == AssemblyNode::Preview)
		enterMarchingCubes(services);
	else if (command == MenuToPreview && volume &&
		(m_assemblyNode == AssemblyNode::EditObject ||
			m_assemblyNode == AssemblyNode::ApplyToBase)) {
		m_assemblyNode = AssemblyNode::Preview;
		m_activePanelItem = 0;
		markVolumeDirty();
	}
	else if (command == MenuToEdit && volume &&
		(m_assemblyNode == AssemblyNode::Preview ||
			m_assemblyNode == AssemblyNode::OffsetObject)) {
		m_assemblyNode = AssemblyNode::EditObject;
		m_activePanelItem = 0;
		markVolumeDirty();
	}
	else if (command == MenuToOffset && volume &&
		(m_assemblyNode == AssemblyNode::EditObject ||
			m_assemblyNode == AssemblyNode::ApplyToBase)) {
		m_assemblyNode = AssemblyNode::OffsetObject;
		m_activePanelItem = 0;
	}
	else if (command == MenuToApply && volume &&
		m_assemblyNode == AssemblyNode::OffsetObject && !editingBrush &&
		canApplyVolumeToBase()) {
		m_assemblyNode = AssemblyNode::ApplyToBase;
		m_activePanelItem = 0;
	}
	else if (command == MenuCommit && volume &&
		m_assemblyNode == AssemblyNode::ApplyToBase) {
		if (commitSPWorkingVolume(*this)) finalizeCommittedBase();
	}
	else if (command >= MenuPrimitiveBase && command < MenuPrimitiveBase + 10 &&
		volume && m_assemblyNode == AssemblyNode::EditObject) {
		activeVolumeState().primitive =
			static_cast<VolumePrimitive>(command - MenuPrimitiveBase);
		markVolumeDirty();
	}
	else if (command >= MenuScaleModeBase && command < MenuScaleModeBase + 4 &&
		volume && m_assemblyNode == AssemblyNode::EditObject) {
		m_objectEditMode = static_cast<ObjectEditMode>(command - MenuScaleModeBase);
		m_objectTransformMode = ObjectTransformMode::Scale;
	}
	else if (command >= MenuRotationModeBase && command < MenuRotationModeBase + 3 &&
		volume && m_assemblyNode == AssemblyNode::EditObject) {
		m_objectRotationMode =
			static_cast<ObjectRotationMode>(command - MenuRotationModeBase);
		m_objectTransformMode = ObjectTransformMode::Rotation;
	}
	else if (command == MenuResetScale && volume &&
		m_assemblyNode == AssemblyNode::EditObject && !injection)
		resetObjectScale();
	else if (command == MenuResetRotation && volume &&
		m_assemblyNode == AssemblyNode::EditObject)
		resetObjectRotation();
	else if (command >= MenuOffsetAxisBase && command < MenuOffsetAxisBase + 3 &&
		volume && m_assemblyNode == AssemblyNode::OffsetObject)
		m_offsetVector = static_cast<OffsetVector>(command - MenuOffsetAxisBase);
	else if (command == MenuResetOffset && volume &&
		m_assemblyNode == AssemblyNode::OffsetObject)
		resetObjectOffset();
	else if (command == MenuToggleInjectionMode && volume &&
		m_assemblyNode == AssemblyNode::OffsetObject && editingBrush)
		cycleVolumeInjectionMode(1);
	else if (command == MenuCommitBrushBase && volume &&
		m_assemblyNode == AssemblyNode::EditObject && editingBrush)
		commitBrushBase();
	else if (command >= MenuMirrorBase && command < MenuMirrorBase + 2 &&
		volume && m_assemblyNode == AssemblyNode::EditObject && editingBrush) {
		m_mirrorMode = command == MenuMirrorBase ? MirrorMode::None : MirrorMode::On;
		markVolumeDirty();
	}
	else return false;

	updateCameraIntent(services);
	syncParticleRendering(services);
	return true;
}


SingleParticleWorkspace::OverlapPreviewStatus 
SingleParticleWorkspace::runtimeOverlapStatus() const {

	if (isSPOverlapPreviewActive())
		return OverlapPreviewStatus::Active;

	const bool outsideCage =
		(m_spOverlapPreviewSensorReady && m_spOverlapPreviewUnsafeCount > 0) ||
		(m_spOverlapPreviewMirrorRequired && m_spMirrorOverlapPreviewSensorReady &&
			m_spMirrorOverlapPreviewUnsafeCount > 0);

	if (outsideCage) return OverlapPreviewStatus::OutsideCage;
	return OverlapPreviewStatus::PositionInNode2;
}

WorkspacePresentation SingleParticleWorkspace::buildLayer1Presentation() const {

	WorkspacePresentation p;
	p.panelVisible = true;
	p.workspaceName = "LAYER 1 -> GRID_3D WORKSPACE CONFIGURATION";
	p.layerLabel = "MODE: SINGLE_PARTICLE";

	WorkspacePanelSection section;

	section.rows.push_back(
		makeRow(
			"[1]: GRID_3D SELECTION", 
			"SINGLE_PARTICLE",
			m_layer1Item == Layer1Item::Workspace
		)
	);

	section.rows.push_back(
		makeRow(
			"[2]: PARTICLE TYPE", 
			objectTypeName(),
			m_layer1Item == Layer1Item::ParticleType
		)
	);

	section.rows.push_back(
		makeRow(
			"[3]: PRESS E TO CONFIGURE SIM",
			"", 
			m_layer1Item == Layer1Item::Configure
		)
	);

	p.sections.push_back(section);

	if (m_objectType == ObjectType::Static) {

		p.statusLine = "STATIC PARTICLE PIPELINE READY.";
		p.statusTone = WorkspaceStatusTone::Ready;
	}
	else {

		p.statusLine = 
			m_objectType == ObjectType::Composite
			? "COMPOSITE PARTICLE PIPELINE RESERVED - VER 0.0.5."
			: "ATOMIC PARTICLE PIPELINE RESERVED.";

		p.statusTone = WorkspaceStatusTone::Warning;
	}

	p.footerLine1 =
		"W / S: Select list     "
		"A / D: Change value";

	p.footerLine2 =
		"E: Configure when LIST 3 selected     "
		"Q: Back one layer";

	return p;
}

WorkspacePresentation SingleParticleWorkspace::buildLayer2Presentation() const {
	WorkspacePresentation p;
	p.panelVisible = true;
	p.workspaceName = "LAYER 2 -> 3D_GRID MODE CONFIGURATION";
	p.layerLabel = "MODE: SINGLE_PARTICLE";
	WorkspacePanelSection section;
	section.rows.push_back(makeRow("[1]: PARTICLE COLOR SELECTION", particleColorName(),
		m_layer2Item == Layer2Item::Color));
	char radius[32];
	std::snprintf(radius, sizeof(radius), "%.4f", m_particleRadius);
	section.rows.push_back(makeRow("[2]: ADJUST PARTICLE RADIUS", radius,
		m_layer2Item == Layer2Item::Radius));
	section.rows.push_back(makeRow("[3]: PARTICLE RENDER MODE", particleRenderModeName(),
		m_layer2Item == Layer2Item::RenderMode));
	section.rows.push_back(makeRow("[4]: RUN SIMULATION LAYER", "",
		m_layer2Item == Layer2Item::Run));
	p.sections.push_back(section);
	p.footerLine1 = "W / S: Select list     A / D: Change value";
	p.footerLine2 = "E: Run when LIST 4 selected     Q: Back one layer";
	return p;
}

WorkspacePresentation SingleParticleWorkspace::buildLayer3Presentation() const {
	WorkspacePresentation p;
	p.runtimeStatus = buildRuntimeStatus();
	p.panelVisible = m_subLayerPanelOpen;
	p.workspaceName = "SINGLE_PARTICLE MODE";
	p.layerLabel = "LAYER 3 -> SIMULATION RUN (SINGLE_PARTICLE)";
	p.panelLayout = WorkspacePanelLayout::SubLayer;
	p.subLayerLabel = subLayerName();
	if (m_subLayer == SubLayer::VolumeRender || m_subLayer == SubLayer::SubLinkEdit)
		p.subLayerLabel = "SUB-LAYER_2 PANEL";
	else if (subLinkPreviewActive()) {
		p.subLayerLabel = "SUB-LAYER_3 PANEL";
		p.panelContextLine = "SUB-LINK PREVIEW";
	}
	else if (m_subLayer == SubLayer::MarchingCubes) {
		p.subLayerLabel = "SUB-LAYER_3 PANEL";
		p.panelContextLine =
			"SUB_LAYER_2 PREVIEW  -------->  SUB_LAYER_3 MC";
	}

	if (m_subLayer == SubLayer::Reference) {
		// ---------------------------------------------------------
		// Always construct the semantic Sub-Layer-0 presentation.
		//
		// panelVisible controls whether ViewPort is opening or
		// closing the panel.  The presentation data must survive
		// during the slide-out animation.
		// ---------------------------------------------------------
		appendReferencePanel(p);

		if (m_selectionArmed) 
			p.statusLine = "PARTICLE SELECTION ARMED";
		else
			p.statusLine = "E: Arm particle selection";

		p.footerLine1 = m_subLayerPanelOpen
			? "W/S: Select    A/D: Change value    E: Activate    TAB: Hide"
			: m_selectedParticle
			? "E: Deselect particle    TAB: Collision setup panel"
			: "W/S: Move workplane    LMB: Select particle";
		p.footerLine2 = "Q: Back";
	}
	else if (m_subLayer == SubLayer::ShapeEdit) {
		appendShapePanel(p);
		p.statusLine = m_selectedParticle
			? "PARTICLE SELECTED - RENDERING SETUP ACTIVE"
			: "SELECT A PARTICLE IN SUB-LAYER_0";
		p.footerLine1 = m_subLayerPanelOpen
			? "W/S: Select    A/D: Change value    E: Activate    TAB: Hide"
			: "TAB: Show rendering setup panel";
		p.footerLine2 = "Q: Back";
	}
	else if (m_subLayer == SubLayer::SubLinkEdit) {
		// Same four-star node rail as mesh assembly; independent node state.
		p.nodeTrack.visible = true;
		p.nodeTrack.activeNode = static_cast<int>(m_subLinkNode);
		p.nodeTrack.nodeCount = static_cast<int>(SubLinkNode::Count);
		const bool jointOffset = m_subLinkNode == SubLinkNode::JointOffset;
		const bool meshAttachment = m_subLinkNode == SubLinkNode::MeshAttachment;
		const bool configureJoint = m_subLinkNode == SubLinkNode::ConfigureJoint;
		p.nodeTrack.activeNodeLabel = configureJoint ?
			(m_subLinkEmitterPanel ? "Node_3: Emitter Configuration" : "Node_3: Configure Joint Node") :
			meshAttachment ? "Node_2: Mesh Attachment" :
			jointOffset ? "Node_1: Joint Node Offset" : "Node_0: Preview SUB-LINK";
		appendSubLinkPanel(p);
		p.statusLine = p.nodeTrack.activeNodeLabel;
		p.footerLine1 = m_subLayerPanelOpen
			? (jointOffset || meshAttachment ? "W/S: Select    A/D: Change value    E: Activate    TAB: Hide"
				: "W/S: Select    A/D: Select link    E: Activate    TAB: Hide")
			: (meshAttachment ? "W/S: Scale    A/D: Rotate    TAB: Panel    RMB: Menu" : "TAB: Show panel    RMB: Menu");
		p.footerLine2 = meshAttachment ? "Q: Joint Node Offset" :
			jointOffset ? "Q: Preview SUB-LINK" : "Q: Render setup";
		if (configureJoint) {
			p.footerLine1 = m_subLayerPanelOpen ? "W/S: Select    A/D: Change    E: Field / Activate    TAB: Hide" :
				"TAB: Show panel    RMB: Menu";
			p.footerLine2 = m_subLinkEmitterPanel ? "Q: Joint Configuration" : "Q: Mesh Attachment";
		}
	}
	else if (subLinkPreviewActive()) {
		appendSubLinkFinalPreviewPanel(p);
		p.statusLine = m_subLinkPreviewBase ? "SUB-LINK PREVIEW" : "NO BASE MESH: LOAD OR COMMIT A BASE FIRST";
		p.statusTone = m_subLinkPreviewBase ? WorkspaceStatusTone::Ready : WorkspaceStatusTone::Warning;
		p.footerLine1 = m_subLayerPanelOpen ? "W/S: Select    A/D: Jog    E: Activate / Reset    TAB: Hide" :
			"W/S: Link    A/D: Jog    E: Reset    RMB: Joint / Save";
		p.footerLine2 = "Q: Sub-Layer_2    VSPA saves rest pose; OBJ exports preview pose";
	}
	else if (m_subLayer == SubLayer::MarchingCubes) {
		// Keep semantic contents alive while the panel slides out.
		appendVolumePanel(p);
		p.statusLine = m_marchingCubes && m_marchingCubes->hasTriangleData()
			? "STATUS: TRIANGLE MESH READY"
			: "STATUS: NO ISO-SURFACE DETECTED";
		p.statusTone = m_marchingCubes && m_marchingCubes->hasTriangleData()
			? WorkspaceStatusTone::Ready : WorkspaceStatusTone::Warning;
		p.footerLine1 = "W/S: Select    E: Activate    TAB: Hide";
		p.footerLine2 = "Q: Back";
	}
	else {
		p.nodeTrack.visible = true;
		p.nodeTrack.activeNode =
			static_cast<int>(m_assemblyNode);
		p.nodeTrack.nodeCount = 4;
		
		static const char* nodeNames[] = {
			"Node_0: Preview Object",
			"Node_1: Edit Object",
			"Node_2: Offset Object",
			"Node_3: Apply To Base"
		};
		
		const int nodeIndex =
			static_cast<int>(m_assemblyNode);

		p.nodeTrack.visible = true;
		p.nodeTrack.activeNode = nodeIndex;
		p.nodeTrack.nodeCount = 4;
		p.nodeTrack.activeNodeLabel = nodeNames[nodeIndex];

		// ---------------------------------------------------------
		// Always construct semantic panel contents.
		//
		// panelVisible controls whether ViewPort opens/closes the
		// panel. Keeping the contents alive prevents invalid access
		// while the panel is animating out after TAB.
		// ---------------------------------------------------------
		appendVolumePanel(p);

		// ---------------------------------------------------------
		// Runtime status.
		// ---------------------------------------------------------
		p.statusLine = nodeNames[nodeIndex];

		// ---------------------------------------------------------
		// Controls.
		// ---------------------------------------------------------
		p.footerLine1 = m_subLayerPanelOpen
			? "W/S: Select    A/D: Change value    "
			"E: Activate    TAB: Hide"
			: "W/S: Scale / Offset    "
			"A/D: Rotate    TAB: Show panel";

		p.footerLine2 =
			"E: Advance    Q: Back    RMB: Menu";
	}
	return p;
}

WorkspacePresentation SingleParticleWorkspace::buildLayer1TransitionPresentation() const {
	return buildLayer1Presentation();
}

WorkspaceRuntimeStatus SingleParticleWorkspace::buildRuntimeStatus() const {

	WorkspaceRuntimeStatus status;
	status.visible = true;

	status.titleLine =
		"LAYER 3 -> SIMULATION RUN "
		"(SINGLE_PARTICLE)";

	status.contextLine =
		string("SINGLE_PARTICLE: ") +
		runtimeSubLayerName();

	status.objectLine =
		buildRuntimeObjectLine();

	status.helpLine =
		buildRuntimeHelpLine();

	// ---------------------------------------------------------
	// GOLD expands the status HUD during shared-volume
	// overlap preview in Node_1 / Node_2.
	// ---------------------------------------------------------
	status.auxiliaryVisible = m_subLayer == 
		SubLayer::VolumeRender &&
		hasInjectionVoxelSelected() &&
		(m_assemblyNode == AssemblyNode::EditObject ||
			m_assemblyNode == AssemblyNode::OffsetObject);

	if (status.auxiliaryVisible) {

		const OverlapPreviewStatus overlap =
			runtimeOverlapStatus();

		status.auxiliaryStatusLine =
			string("OVERLAP PREVIEW { ") +
			overlapStatusName(overlap) +
			" }";

		switch (overlap) {

		case OverlapPreviewStatus::Active:
			status.auxiliaryStatusTone = WorkspaceStatusTone::Ready;
			break;

		case OverlapPreviewStatus::OutsideCage:
			status.auxiliaryStatusTone = WorkspaceStatusTone::Caution;
			break;

		default:
			status.auxiliaryStatusTone = WorkspaceStatusTone::Neutral;
			break;
		}

		status.auxiliaryReferenceLine =
			"REFERENCE FRAME { VOLUME_0 }";

		status.auxiliaryTargetLine =
			string("EDIT TARGET { ") +
			editTargetName() +
			" }";
	}

	return status;
}

void SingleParticleWorkspace::appendReferencePanel(WorkspacePresentation& p) const {
	WorkspacePanelSection object;
	object.heading = "Particle Object:";
	object.rows.push_back(makeRow("OBJECT TYPE", objectTypeName(), false));
	p.sections.push_back(object);

	WorkspacePanelSection collision;
	collision.heading = "Collision Proxy:";
	collision.rows.push_back(makeRow("[1]: COLLISION SHAPE", collisionShapeName(),
		m_activePanelItem == 0));
	p.sections.push_back(collision);

	WorkspacePanelSection assets;
	assets.heading = "Static Particle Asset:";
	assets.rows.push_back(makeRow("[2]: LOAD STATIC PARTICLE", "", m_activePanelItem == 1));
	assets.rows.push_back(makeRow("[3]: SAVE ACTIVE PARTICLE", "", m_activePanelItem == 2));
	p.sections.push_back(assets);

	WorkspacePanelSection next;
	next.heading = "Next Sub-Layer:";
	next.rows.push_back(makeRow("[4]: RENDERING SETUP", "", m_activePanelItem == 3));
	p.sections.push_back(next);
}

void SingleParticleWorkspace::appendShapePanel(WorkspacePresentation& p) const {
	WorkspacePanelSection render;
	render.heading = "Render Source:";
	render.rows.push_back(makeRow("[1]: RENDER SOURCE",
		m_particleRenderMode == ParticleRenderMode::Mesh ? "MESH" : "PARTICLE",
		m_activePanelItem == 0));
	p.sections.push_back(render);

	WorkspacePanelSection bound;
	bound.heading = "Mesh Scale Bound:";
	bound.rows.push_back(makeRow("[2]: MESH BOUND",
		m_meshBoundMode == MeshBoundMode::Fill ? "FILL" : "DEFAULT",
		m_activePanelItem == 1));
	p.sections.push_back(bound);

	WorkspacePanelSection debug;
	debug.heading = "Debug Presentation:";
	const char* display = m_displayMode == DisplayMode::Wireframe
		? "WIREFRAME" : m_displayMode == DisplayMode::RenderAndCollision
		? "RENDER + COLLISION" : "RENDER";
	debug.rows.push_back(makeRow("[3]: DISPLAY MODE", display,
		m_activePanelItem == 2));
	debug.rows.push_back(makeRow("[4]: RENDER CAGE",
		m_renderCageVisible ? "ON" : "OFF", m_activePanelItem == 3));
	p.sections.push_back(debug);

	WorkspacePanelSection traversal;
	traversal.heading = "Next / Prev Sub-Layer:";
	traversal.rows.push_back(makeRow("[5]: MESH / VOLUME PREVIEW AND EDIT", "",
		m_activePanelItem == 4));
	traversal.rows.push_back(makeRow("[6]: SUB-LINK PREVIEW AND EDIT", "",
		m_activePanelItem == 5));
	traversal.rows.push_back(makeRow("[7]: RETURN TO COLLISION SET UP", "",
		m_activePanelItem == 6));
	p.sections.push_back(traversal);
}

void SingleParticleWorkspace::appendSubLinkNode3Panel(WorkspacePresentation& p) const {
	const auto& slot = m_subLinkSlots[m_selectedSubLink];
	const auto number = [](float value) {
		char text[32];
		std::snprintf(text, sizeof(text), "%.3f", value);
		return std::string(text);
	};
	const auto row = [&](int index, const std::string& label, const std::string& value = "") {
		return makeRow("[" + std::to_string(index + 1) + "]: " + label, value, m_activePanelItem == index);
	};
	if (m_subLinkEmitterPanel) {
		const auto& emitter = slot.emitters[slot.selectedEmitter];
		WorkspacePanelSection selection;
		selection.heading = std::string("Emitter Configuration: ") + subLinkName(m_selectedSubLink);
		selection.rows.push_back(row(0, "SELECT EMITTER", std::string(subLinkEmitterName(slot.selectedEmitter)) +
			(emitter.enabled ? " [ENABLED]" : " [EMPTY]")));
		selection.rows.push_back(row(1, "CREATE EMITTER"));
		selection.rows.push_back(row(2, "DELETE EMITTER"));
		p.sections.push_back(selection);
		WorkspacePanelSection offset;
		offset.heading = "Emitter Offset:";
		offset.rows.push_back(row(3, "X OFFSET", emitter.enabled ? number(emitter.offset.x) : "---"));
		offset.rows.push_back(row(4, "Y OFFSET", emitter.enabled ? number(emitter.offset.y) : "---"));
		offset.rows.push_back(row(5, "Z OFFSET", emitter.enabled ? number(emitter.offset.z) : "---"));
		p.sections.push_back(offset);
		WorkspacePanelSection direction;
		direction.heading = "Emitter Direction:";
		direction.rows.push_back(row(6, "PITCH", emitter.enabled ? std::to_string(emitter.pitchDeg) : "---"));
		direction.rows.push_back(row(7, "YAW", emitter.enabled ? std::to_string(emitter.yawDeg) : "---"));
		p.sections.push_back(direction);
		WorkspacePanelSection property;
		property.heading = "Emitter Property:";
		property.rows.push_back(row(8, "TYPE", emitter.enabled ? subLinkEmitterTypeName(emitter.type) : "---"));
		p.sections.push_back(property);
		WorkspacePanelSection nav;
		nav.heading = "Next/Prev Panel:";
		nav.rows.push_back(row(9, "RETURN TO JOINT CONFIGURATION"));
		p.sections.push_back(nav);
		return;
	}
	const int rows = subLinkJointLimitRowCount();
	WorkspacePanelSection joint;
	joint.heading = std::string("=== Edit ") + subLinkName(m_selectedSubLink) + " {" +
		subLinkJointTypeName(slot.jointType) + "} ===";
	const auto focus = [&](int i, int field) { return m_activePanelItem == i && m_subLinkLimitField == field ? "*" : ""; };
	if (slot.jointType == SubLinkJointType::Revolute) {
		static const char* axes[] = { "PITCH", "YAW", "ROLL" };
		for (int i = 0; i < 3; ++i) {
			const auto& limit = slot.axisLimits[i];
			joint.rows.push_back(row(i, std::string(axes[i]) + " [" + focus(i, 0) +
				(limit.enabled ? "ENABLE" : "NONE") + "] {" + focus(i, 1) + "MIN:" +
				std::to_string(limit.minDeg) + "} {" + focus(i, 2) + "MAX:" + std::to_string(limit.maxDeg) + "}"));
		}
	}
	else if (slot.jointType == SubLinkJointType::Slide) {
		joint.rows.push_back(row(0, std::string("SLIDE {") + focus(0, 0) + "MIN:" +
			number(slot.slideMin) + "} {" + focus(0, 1) + "MAX:" + number(slot.slideMax) + "}"));
	}
	p.sections.push_back(joint);
	WorkspacePanelSection emitters;
	emitters.heading = "Emitter Configuration:";
	emitters.rows.push_back(row(rows, "CONFIGURE EMITTER NODES", std::to_string(subLinkEnabledEmitterCount()) + "/4"));
	p.sections.push_back(emitters);
	WorkspacePanelSection apply;
	apply.heading = "Apply Joint:";
	apply.rows.push_back(row(rows + 1, slot.jointCommitted ? "COMMIT JOINT NODE [READY]" : "COMMIT JOINT NODE"));
	p.sections.push_back(apply);
	WorkspacePanelSection nav;
	nav.heading = "Next/Prev Node:";
	nav.rows.push_back(row(rows + 2, "PREVIEW SUB-LINK"));
	nav.rows.push_back(row(rows + 3, "CONFIGURE MESH ATTACHMENT"));
	p.sections.push_back(nav);
}

void SingleParticleWorkspace::appendSubLinkPanel(WorkspacePresentation& p) const {
	p.subLayerPanelLayout = WorkspaceSubLayerPanelLayout::SubLinkPreview;
	if (m_subLinkNode == SubLinkNode::ConfigureJoint) {
		appendSubLinkNode3Panel(p);
		return;
	}

	if (m_subLinkNode == SubLinkNode::JointOffset) {
		const auto& slot = m_subLinkSlots[m_selectedSubLink];
		const auto formatOffset = [](float value) {
			char text[32];
			std::snprintf(text, sizeof(text), "%.3f", value);
			return std::string(text);
		};
		WorkspacePanelSection joint;
		joint.heading = "Joint Offset:";
		joint.rows.push_back(makeRow("[1]: X OFFSET", formatOffset(slot.jointOffset.x), m_activePanelItem == 0));
		joint.rows.push_back(makeRow("[2]: Y OFFSET", formatOffset(slot.jointOffset.y), m_activePanelItem == 1));
		joint.rows.push_back(makeRow("[3]: Z OFFSET", formatOffset(slot.jointOffset.z), m_activePanelItem == 2));
		joint.rows.push_back(makeRow("[4]: JOINT TYPE", subLinkJointTypeName(slot.jointType), m_activePanelItem == 3));
		p.sections.push_back(joint);
		WorkspacePanelSection navigation;
		navigation.heading = "Next/Prev Node:";
		// Keep the requested visual ordering and row labels.
		navigation.rows.push_back(makeRow("[6]: CONFIGURE MESH ATTACHMENT", "", m_activePanelItem == 4));
		navigation.rows.push_back(makeRow("[5]: PREVIEW SUB-LINK", "", m_activePanelItem == 5));
		p.sections.push_back(navigation);
		return;
	}

	if (m_subLinkNode == SubLinkNode::MeshAttachment) {
		const auto& slot = m_subLinkSlots[m_selectedSubLink];
		const auto formatOffset = [](float value) {
			char text[32];
			std::snprintf(text, sizeof(text), "%.3f", value);
			return std::string(text);
		};
		WorkspacePanelSection mesh;
		mesh.heading = "Mesh Offset:";
		mesh.rows.push_back(makeRow("[1]: X OFFSET", formatOffset(slot.meshOffset.x), m_activePanelItem == 0));
		mesh.rows.push_back(makeRow("[2]: Y OFFSET", formatOffset(slot.meshOffset.y), m_activePanelItem == 1));
		mesh.rows.push_back(makeRow("[3]: Z OFFSET", formatOffset(slot.meshOffset.z), m_activePanelItem == 2));
		std::string name = slot.attachmentMesh ? slot.attachmentMesh->name : "NONE";
		if (name.size() > 29) name = name.substr(0, 26) + "...";
		mesh.rows.push_back(makeRow("[4]: LOAD MESH { " + name + " }" +
			(slot.attachmentMesh ? " [READY]" : " [---]"), "", m_activePanelItem == 3));
		p.sections.push_back(mesh);
		WorkspacePanelSection rotation;
		rotation.heading = "Rotation Angle Increment:";
		rotation.rows.push_back(makeRow("[5]: Deg",
			std::to_string(kSubLinkRotationSteps[slot.rotationIncrementIndex]), m_activePanelItem == 4));
		p.sections.push_back(rotation);
		WorkspacePanelSection navigation;
		navigation.heading = "Next/Prev Node:";
		navigation.rows.push_back(makeRow("[6]: CONFIGURE JOINT NODE", "", m_activePanelItem == 5));
		navigation.rows.push_back(makeRow("[7]: JOINT NODE OFFSET", "", m_activePanelItem == 6));
		p.sections.push_back(navigation);
		return;
	}

	WorkspacePanelSection config;
	config.heading = "Sub-Link Configuration:";
	config.rows.push_back(makeRow("[1]: SELECT SUB-LINK", subLinkName(m_selectedSubLink), m_activePanelItem == 0));
	config.rows.push_back(makeRow("[2]: CREATE SUB-LINK", "", m_activePanelItem == 1));
	config.rows.push_back(makeRow("[3]: DELETE SUB-LINK", "", m_activePanelItem == 2));
	p.sections.push_back(config);

	WorkspacePanelSection nextNode;
	nextNode.heading = "Next-Node:";
	nextNode.rows.push_back(makeRow("[4]: EDIT SELECTED SUB-LINK", "", m_activePanelItem == 3));
	p.sections.push_back(nextNode);

	WorkspacePanelSection traversal;
	traversal.heading = "Next/Previous Sub-Layer:";
	traversal.rows.push_back(makeRow("[5]: PREVIEW/SAVE SUB-LINK ASSEMBLY", "", m_activePanelItem == 4));
	traversal.rows.push_back(makeRow("[6]: RENDER SETUP", "", m_activePanelItem == 5));
	p.sections.push_back(traversal);
}

void SingleParticleWorkspace::appendSubLinkFinalPreviewPanel(WorkspacePresentation& p) const {
	p.subLayerPanelLayout = WorkspaceSubLayerPanelLayout::SubLinkPreview;
	const auto row = [&](int item, const std::string& label, const std::string& value = "") {
		auto r = makeRow("[" + std::to_string(item + 1) + "]: " + label, value, m_activePanelItem == item);
		if (!subLinkPreviewRowAvailable(item)) r.selectable = false;
		return r;
	};
	const auto& slot = m_subLinkSlots[m_selectedSubLink];
	const auto& pose = m_subLinkPreviewPoses[m_selectedSubLink];
	WorkspacePanelSection selection;
	selection.heading = "Sub-Link Configuration:";
	selection.rows.push_back(row(0, "SELECT SUB-LINK", slot.enabled ? subLinkName(m_selectedSubLink) : "NONE"));
	p.sections.push_back(selection);

	WorkspacePanelSection joint;
	joint.heading = std::string("SUB-LINK {") + (slot.enabled ? subLinkName(m_selectedSubLink) : "NONE") + "}";
	if (slot.enabled && slot.jointType == SubLinkJointType::Revolute) {
		const char* axes[] = { "PITCH", "YAW", "ROLL" };
		const float values[] = { pose.rotationDegrees.x, pose.rotationDegrees.y, pose.rotationDegrees.z };
		for (int axis = 0; axis < 3; ++axis)
			joint.rows.push_back(row(axis + 1, axes[axis], slot.axisLimits[axis].enabled ?
				std::to_string(static_cast<int>(values[axis])) : "NONE"));
	}
	else if (slot.enabled && slot.jointType == SubLinkJointType::Slide) {
		char text[32];
		std::snprintf(text, sizeof(text), "%.3f", pose.slide);
		joint.rows.push_back(row(1, "SLIDE", text));
	}
	else joint.rows.push_back(makeInfoRow("JOINT:", "NONE"));
	p.sections.push_back(joint);

	WorkspacePanelSection save;
	save.heading = "Save SUB-LINK:";
	save.rows.push_back(row(4, "SAVE STATIC_PARTICLE SUB-LINK"));
	save.rows.push_back(row(5, "SAVE STATIC_PARTICLE SUB-LINK AS"));
	save.rows.push_back(row(6, "EXPORT .OBJ"));
	p.sections.push_back(save);
	WorkspacePanelSection previous;
	previous.heading = "Previous Sub-layer:";
	previous.rows.push_back(row(7, "TO SUB-LAYER_2"));
	p.sections.push_back(previous);
	WorkspacePanelSection next;
	next.heading = "Next Sub-Layer:";
	next.rows.push_back(row(8, "RETURN TO SUB-LAYER_0"));
	p.sections.push_back(next);
}

void SingleParticleWorkspace::appendVolumePanel(WorkspacePresentation& p) const {
	if (m_subLayer == SubLayer::MarchingCubes) {
		p.subLayerPanelLayout =
			WorkspaceSubLayerPanelLayout::MarchingCubesReport;
		p.panelContextLine =
			"SUB_LAYER_2 PREVIEW  -------->  SUB_LAYER_3 MC";

		WorkspacePanelSection report;
		report.heading = "MC CLASSIFICATION REPORT";
		if (m_marchingCubes) {
			const uint3 grid = m_marchingCubes->getGridSize();
			const unsigned int active = m_marchingCubes->getActiveVoxelCount();
			const unsigned int total = m_marchingCubes->getNumVoxels();
			// Save and OBJ export both use the indexed mesh after UV seam splits.
			const auto& mesh = m_marchingCubes->getCanonicalMesh();
			const double percent = total > 0
				? 100.0 * static_cast<double>(active) /
					static_cast<double>(total)
				: 0.0;
			char value[192];
			std::snprintf(value, sizeof(value),
				"%u x %u x %u    |    ISO: 0.0000", grid.x, grid.y, grid.z);
			report.rows.push_back(makeInfoRow("Grid:", value));
			std::snprintf(value, sizeof(value), "%u / %u    (%.2f%%)",
				active, total, percent);
			report.rows.push_back(makeInfoRow("Active cells:", value));
			std::snprintf(value, sizeof(value),
				"%zu vertices    |    %zu triangles", mesh.positions.size(), mesh.triangleCount());
			report.rows.push_back(makeInfoRow("Output:", value));
			const bool meshReady = m_marchingCubes->hasTriangleData();
			const bool hasSurface = active > 0 && m_marchingCubes->getTotalVertexCount() > 0;
			report.rows.push_back(makeInfoRow("STATUS:",
				meshReady ? "TRIANGLE MESH READY"
				: hasSurface ? "CLASSIFIED / EXTRACTION INCOMPLETE"
				: "NO ISO-SURFACE DETECTED",
				meshReady ? WorkspaceStatusTone::Ready
				: WorkspaceStatusTone::Warning));
		}
		else {
			report.rows.push_back(makeInfoRow(
				"Marching Cubes classification data unavailable.", "",
				WorkspaceStatusTone::Warning));
		}
		p.sections.push_back(report);

		WorkspacePanelSection output;
		output.heading = "Output:";
		output.rows.push_back(makeRow("[1] SAVE STATIC PARTICLE", "",
			m_activePanelItem == 0));
		output.rows.push_back(makeRow("[2] SAVE STATIC PARTICLE AS", "",
			m_activePanelItem == 1));
		output.rows.push_back(makeRow("[3] EXPORT .OBJ", "",
			m_activePanelItem == 2));
		p.sections.push_back(output);

		WorkspacePanelSection previous;
		previous.heading = "Previous Sub-layer:";
		previous.rows.push_back(makeRow("[4] To Sub-Layer_2 Preview", "",
			m_activePanelItem == 3));
		p.sections.push_back(previous);

		WorkspacePanelSection next;
		next.heading = "Next Sub-layer:";
		next.rows.push_back(makeRow("[5] RETURN TO SUB-LAYER_0", "",
			m_activePanelItem == 4));
		p.sections.push_back(next);
		return;
	}

	if (m_assemblyNode == AssemblyNode::Preview) {
		p.subLayerPanelLayout =
			WorkspaceSubLayerPanelLayout::AssemblyPreview;
		if (m_compareStage == CompareStage::ChooseAction)
			p.referenceAction = m_clearReferenceSelected ? WorkspaceReferenceAction::Clear : WorkspaceReferenceAction::Load;

		WorkspacePanelSection injection;
		injection.heading = "Volume Injection:";
		injection.rows.push_back(makeRow("[1]: INJECTION VOXELS",
			injectionVoxelName(), m_activePanelItem == 0));
		p.sections.push_back(injection);

		const auto& current = comparison();
		WorkspacePanelSection compare;
		compare.heading = "Compare / Preview Models:";
		char rail[24];
		std::snprintf(rail, sizeof(rail), " [ %.3f ]", current.rail);
		const std::string label = std::string("[2]: LOAD VOXEL { ") + voxelName(current.voxel) +
			" }" + (current.voxel == InjectionVoxel::None ? " [ --- ]" : rail);
		compare.rows.push_back(makeRow(label, "", m_activePanelItem == PREVIEW_LIST_REFERENCE));
		if (showingReference()) {
			char scale[80];
			std::snprintf(scale, sizeof(scale), "WORKING SCALE: %.2fx     REFERENCE: 1.00x     %s",
				current.workingScale, m_compareStage == CompareStage::Distance ? "ADJUST RAIL" : "PREVIEW ACTIVE");
			compare.notes.push_back("MODEL: " + current.model->name);
			compare.notes.push_back(scale);
		}
		else if (m_compareStage == CompareStage::Voxel) {
			compare.notes.push_back("Choose a reference voxel.");
		}
		else compare.notes.push_back(m_compareStage == CompareStage::Picker ?
			"Select a saved model" : "NO REFERENCE MODEL LOADED");
		p.sections.push_back(compare);

		WorkspacePanelSection nextNode;
		nextNode.heading = "Next Node:";
		nextNode.rows.push_back(makeRow("[3]: EDIT OBJECT", "", m_activePanelItem == 2));
		p.sections.push_back(nextNode);

		WorkspacePanelSection traversal;
		traversal.heading = "Next / Previous Sub-Layer:";
		traversal.rows.push_back(makeRow("[4]: RUN MC_MODE", "", m_activePanelItem == 3));
		traversal.rows.push_back(makeRow("[5]: RENDER SETUP", "", m_activePanelItem == 4));
		p.sections.push_back(traversal);
		return;
	}

	const bool injection = hasInjectionVoxelSelected();
	const bool volume1 = injection && isEditingInjectionVoxel1();
	const char* target = volume1 ? "VOLUME_1" : "VOLUME_0";

	if (m_assemblyNode == AssemblyNode::EditObject) {
		WorkspacePanelSection edit;
		if (!injection) {
			p.subLayerPanelLayout =
				WorkspaceSubLayerPanelLayout::AssemblyEditVolume0;
			edit.heading = "=== Edit Volume_0 ===";
			p.sections.push_back(edit);

			WorkspacePanelSection primitives;
			primitives.heading = "Object Primitives:";
			primitives.rows.push_back(makeRow("[1] Select Object",
				volumePrimitiveName(), m_activePanelItem == 0));
			p.sections.push_back(primitives);

			WorkspacePanelSection rotation;
			rotation.heading = "Rotation Angle Increment:";
			rotation.rows.push_back(makeRow("[2] Deg",
				std::to_string(rotationIncrementDegrees()),
				m_activePanelItem == 1));
			p.sections.push_back(rotation);

			WorkspacePanelSection traversal;
			traversal.heading = "Next/Prev Node:";
			traversal.rows.push_back(makeRow("[3] Offset Object", "",
				m_activePanelItem == 2));
			traversal.rows.push_back(makeRow("[4] Preview Object", "",
				m_activePanelItem == 3));
			char transform[240];
			std::snprintf(transform, sizeof(transform),
				"Scale %s %.2f/%.2f/%.2f/%.2f | Rot %s %.0f/%.0f/%.0f",
				objectEditModeName(), m_volume0State.scaleWhole,
				m_volume0State.scaleX, m_volume0State.scaleY,
				m_volume0State.scaleZ, objectRotationModeName(),
				m_volume0State.pitchDeg, m_volume0State.yawDeg,
				m_volume0State.rollDeg);
			traversal.notes.push_back(transform);
			p.sections.push_back(traversal);
			return;
		}

		p.subLayerPanelLayout = volume1
			? WorkspaceSubLayerPanelLayout::AssemblyEditTargetVolume1
			: WorkspaceSubLayerPanelLayout::AssemblyEditTargetVolume0;
		edit.heading = "Select Volume To Edit:";
		edit.rows.push_back(makeRow("[1] Edit", target, m_activePanelItem == 0));
		edit.rows.push_back(makeRow("[2] Select Object",
			volumePrimitiveName(), m_activePanelItem == 1));
		p.sections.push_back(edit);

		if (!volume1) {
			WorkspacePanelSection rotation;
			rotation.heading = "Rotation Angle Increment:";
			rotation.rows.push_back(makeRow("[3] Deg",
				std::to_string(rotationIncrementDegrees()),
				m_activePanelItem == 2));
			p.sections.push_back(rotation);

			WorkspacePanelSection traversal;
			traversal.heading = "Next/Prev Node:";
			traversal.rows.push_back(makeRow("[4] Offset Object", "",
				m_activePanelItem == 3));
			traversal.rows.push_back(makeRow("[5] Preview Object", "",
				m_activePanelItem == 4));
			char transform[240];
			std::snprintf(transform, sizeof(transform),
				"Volume_0 | Scale %s %.2f/%.2f/%.2f/%.2f | Rot %s %.0f/%.0f/%.0f",
				objectEditModeName(), m_volume0State.scaleWhole,
				m_volume0State.scaleX, m_volume0State.scaleY,
				m_volume0State.scaleZ, objectRotationModeName(),
				m_volume0State.pitchDeg, m_volume0State.yawDeg,
				m_volume0State.rollDeg);
			traversal.notes.push_back(transform);
			p.sections.push_back(traversal);
		}
		else {
			WorkspacePanelSection brush;
			brush.heading = "Reset Injection Brush Base:";
			brush.rows.push_back(makeRow("[3] Commit Brush Base", "",
				m_activePanelItem == 2));
			p.sections.push_back(brush);

			WorkspacePanelSection mirror;
			mirror.heading = "Mirrored Injection:";
			mirror.rows.push_back(makeRow("[4] MIRROR",
				m_mirrorMode == MirrorMode::On ? "ON" : "NONE",
				m_activePanelItem == 3));
			mirror.notes.push_back(
				"Commit Brush Base bakes VOLUME_1 rotation into its local basis.");
			mirror.notes.push_back("No fuse/cut is applied here.");
			p.sections.push_back(mirror);
		}
		return;
	}

	if (m_assemblyNode == AssemblyNode::OffsetObject) {
		if (!injection) {
			p.subLayerPanelLayout =
				WorkspaceSubLayerPanelLayout::AssemblyOffsetVolume0;
			WorkspacePanelSection offset;
			offset.heading = "Offset Grid Vector:";
			offset.rows.push_back(makeRow("[1]: Offset", offsetVectorName(),
				m_activePanelItem == 0));
			char increment[32];
			std::snprintf(increment, sizeof(increment), "%.3g", m_offsetIncrement);
			offset.rows.push_back(makeRow("[2]: Increments", increment,
				m_activePanelItem == 1));
			p.sections.push_back(offset);

			WorkspacePanelSection traversal;
			traversal.heading = "Next/Prev Node:";
			std::string state = !m_volumeBoundarySensorReady ? "CHECKING"
				: isSPVolumeBoundarySafe() ? "READY"
				: "BLOCKED: " + std::to_string(m_volumeBoundaryUnsafeCount) +
					" PATCHES";
			WorkspacePanelRow apply = makeRow("[3]: Apply To Base", state,
				m_activePanelItem == 2);
			apply.selectable = canApplyVolumeToBase();
			apply.tone = apply.selectable
				? WorkspaceStatusTone::Ready : WorkspaceStatusTone::Warning;
			traversal.rows.push_back(apply);
			traversal.rows.push_back(makeRow("[4]: Edit Object", "",
				m_activePanelItem == 3));
			p.sections.push_back(traversal);
			return;
		}

		p.subLayerPanelLayout = volume1
			? WorkspaceSubLayerPanelLayout::AssemblyOffsetTargetVolume1
			: WorkspaceSubLayerPanelLayout::AssemblyOffsetTargetVolume0;
		WorkspacePanelSection targetSection;
		targetSection.heading = "Edit Offset Volume:";
		targetSection.rows.push_back(makeRow("[1]: Select", target,
			m_activePanelItem == 0));
		p.sections.push_back(targetSection);

		WorkspacePanelSection offset;
		offset.heading = "Offset Grid Vector:";
		offset.rows.push_back(makeRow("[2]: Offset", offsetVectorName(),
			m_activePanelItem == 1));
		char increment[32];
		std::snprintf(increment, sizeof(increment), "%.3g", m_offsetIncrement);
		offset.rows.push_back(makeRow("[3]: Increments", increment,
			m_activePanelItem == 2));
		p.sections.push_back(offset);

		if (volume1) {
			WorkspacePanelSection mode;
			mode.heading = "Voxel Injection Mode:";
			mode.rows.push_back(makeRow("[4]: Inject",
				m_injectionMode == InjectionMode::Cut ? "CUT" : "FUSE",
				m_activePanelItem == 3));
			mode.notes.push_back(
				"VOLUME_1 offset edits the injection brush local placement.");
			mode.notes.push_back(
				"Switch to VOLUME_0 to drive rail depth and final apply.");
			p.sections.push_back(mode);
		}
		else {
			WorkspacePanelSection rail;
			rail.heading = "Injection Rail:";
			char railValue[32];
			std::snprintf(railValue, sizeof(railValue), "%.3f", m_injectionRailT);
			rail.rows.push_back(makeRow("[4]: Injection Vector", railValue,
				m_activePanelItem == 3));
			p.sections.push_back(rail);

			WorkspacePanelSection traversal;
			traversal.heading = "Next/Prev Node:";
			const bool cut = m_injectionMode == InjectionMode::Cut;
			std::string state = cut ? "READY"
				: !m_volumeBoundarySensorReady ? "CHECKING"
				: isSPVolumeBoundarySafe() ? "READY"
				: "BLOCKED: " + std::to_string(m_volumeBoundaryUnsafeCount) +
					" PATCHES";
			WorkspacePanelRow apply = makeRow(
				cut ? "[5]: Cut Voxel From Anchor" : "[5]: Fuse Voxel To Anchor",
				state, m_activePanelItem == 4);
			apply.selectable = canApplyVolumeToBase();
			apply.tone = apply.selectable
				? WorkspaceStatusTone::Ready : WorkspaceStatusTone::Warning;
			traversal.rows.push_back(apply);
			traversal.rows.push_back(makeRow("[6]: Edit Object", "",
				m_activePanelItem == 5));
			p.sections.push_back(traversal);
		}
		return;
	}

	p.subLayerPanelLayout =
		WorkspaceSubLayerPanelLayout::AssemblyApply;
	WorkspacePanelSection apply;
	apply.heading = std::string("Apply Operation Mode { ") +
		(m_injectionMode == InjectionMode::Cut ? "CUT" : "FUSE") + " }";
	apply.rows.push_back(makeRow("[1]: Commit / Loop Back To Preview", "",
		m_activePanelItem == 0));
	p.sections.push_back(apply);

	WorkspacePanelSection traversal;
	traversal.heading = "Next/Prev Node:";
	traversal.rows.push_back(makeRow("[2]: Preview Object", "",
		m_activePanelItem == 1));
	traversal.rows.push_back(makeRow("[3]: Offset Object", "",
		m_activePanelItem == 2));
	p.sections.push_back(traversal);
}

const char* SingleParticleWorkspace::objectTypeName() const {
	switch (m_objectType) {
	case ObjectType::Composite: return "COMPOSITE";
	case ObjectType::Atomic: return "ATOMIC";
	default: return "STATIC";
	}
}

const char* SingleParticleWorkspace::particleColorName() const {
	switch (m_particleColor) {
	case ParticleColor::Blue: return "BLUE";
	case ParticleColor::Green: return "GREEN";
	default: return "RED";
	}
}

const char* SingleParticleWorkspace::particleRenderModeName() const {
	return m_particleRenderMode == ParticleRenderMode::Mesh ? "MESH" : "DEFAULT";
}

const char* SingleParticleWorkspace::subLayerName() const {
	switch (m_subLayer) {
	case SubLayer::ShapeEdit: return "SUB-LAYER_1 -> RENDERING SETUP";
	case SubLayer::VolumeRender: return "SUB-LAYER_2 -> MESH / VOLUME PREVIEW AND EDIT";
	case SubLayer::SubLinkEdit: return "SUB-LAYER_2 -> SUB-LINK PREVIEW AND EDIT";
	case SubLayer::SubLinkPreview: return "SUB-LAYER_3 -> SUB-LINK PREVIEW";
	case SubLayer::MarchingCubes: return "SUB-LAYER_3 -> MARCHING CUBES";
	default: return "SUB-LAYER_0 -> COLLISION SETUP";
	}
}

const char* SingleParticleWorkspace::collisionShapeName() const {
	switch (m_collisionShape) {
	case CollisionShape::Block: return "BLOCK";
	case CollisionShape::Capsule: return "CAPSULE";
	case CollisionShape::Cone: return "CONE";
	case CollisionShape::DeformableSphere: return "DEFORMABLE SPHERE";
	default: return "SPHERE";
	}
}

const char* SingleParticleWorkspace::volumePrimitiveName() const {
	switch (getResolvedVolumePrimitiveSelection()) {
	case VolumePrimitive::Base: return "BASE";
	case VolumePrimitive::Torus: return "TORUS";
	case VolumePrimitive::Block: return "BLOCK";
	case VolumePrimitive::Cylinder: return "CYLINDER";
	case VolumePrimitive::Cone: return "CONE";
	case VolumePrimitive::Capsule: return "CAPSULE";
	case VolumePrimitive::Wedge: return "WEDGE";
	case VolumePrimitive::DeltaWing: return "DELTA_WING";
	case VolumePrimitive::Frustum: return "FRUSTUM";
	default: return "SPHERE";
	}
}

const char* SingleParticleWorkspace::injectionVoxelName() const {
	return voxelName(m_injectionVoxel);
}

const char* SingleParticleWorkspace::voxelName(InjectionVoxel voxel) {
	static const char* names[] = {
		"NONE", "VOXEL_211", "VOXEL_121", "VOXEL_011", "VOXEL_112",
		"VOXEL_101", "VOXEL_110", "VOXEL_120", "VOXEL_221", "VOXEL_122",
		"VOXEL_021", "VOXEL_201", "VOXEL_100", "VOXEL_001", "VOXEL_102",
		"VOXEL_010", "VOXEL_210", "VOXEL_012", "VOXEL_212", "VOXEL_202",
		"VOXEL_020", "VOXEL_220", "VOXEL_002", "VOXEL_200", "VOXEL_022",
		"VOXEL_222", "VOXEL_000"
	};
	const int value = static_cast<int>(voxel);
	return value >= 0 && value < static_cast<int>(InjectionVoxel::Count)
		? names[value] : "NONE";
}

const char* SingleParticleWorkspace::runtimeSubLayerName() const {
	switch (m_subLayer) {

	case SubLayer::Reference:
		return "SUB_LAYER_0 COLLISION SETUP";

	case SubLayer::ShapeEdit:
		return "SUB_LAYER_1 RENDERING SETUP";

	case SubLayer::VolumeRender:
		return "SUB_LAYER_2 MESH / VOLUME PREVIEW AND EDIT";

	case SubLayer::SubLinkEdit:
		if (m_subLinkNode == SubLinkNode::ConfigureJoint) return m_subLinkEmitterPanel ?
			"SUB_LAYER_2 SUB-LINK NODE_3 EMITTER CONFIGURATION" : "SUB_LAYER_2 SUB-LINK NODE_3 JOINT CONFIGURATION";
		if (m_subLinkNode == SubLinkNode::MeshAttachment) return "SUB_LAYER_2 SUB-LINK NODE_2 MESH ATTACHMENT";
		return m_subLinkNode == SubLinkNode::JointOffset
			? "SUB_LAYER_2 SUB-LINK NODE_1 JOINT OFFSET" : "SUB_LAYER_2 SUB-LINK NODE_0";

	case SubLayer::SubLinkPreview:
		return "SUB_LAYER_3 SUB-LINK PREVIEW";
	case SubLayer::MarchingCubes:
		return "SUB_LAYER_3 MARCHING CUBES";

	default:
		return "UNKNOWN_SINGLE_PARTICLE_SUB_LAYER";
	}
}

const char* SingleParticleWorkspace::objectTransformModeName() const {
	return m_objectTransformMode == ObjectTransformMode::Rotation
		? "Rotation"
		: "Scale";
}

const char* SingleParticleWorkspace::objectEditModeName() const {
	switch (m_objectEditMode) {

	case ObjectEditMode::ScaleZ:
		return "Scale z-axis";

	case ObjectEditMode::ScaleY:
		return "Scale y-axis";

	case ObjectEditMode::ScaleX:
		return "Scale x-axis";

	default:
		return "Scale whole object";
	}
}

const char* SingleParticleWorkspace::objectRotationModeName() const {
	switch (m_objectRotationMode) {

	case ObjectRotationMode::Yaw:
		return "Yaw";

	case ObjectRotationMode::Roll:
		return "Roll";

	default:
		return "Pitch";
	}
}

const char* SingleParticleWorkspace::offsetVectorName() const {
	switch (m_offsetVector) {

	case OffsetVector::Y:
		return "Y-VECTOR";

	case OffsetVector::Z:
		return "Z-VECTOR";

	default:
		return "X-VECTOR";
	}
}

const char* SingleParticleWorkspace::editTargetName() const {
	return m_editTarget == EditTarget::Volume1
		? "VOLUME_1"
		: "VOLUME_0";
}

const char* SingleParticleWorkspace::overlapStatusName(OverlapPreviewStatus status) const {
	switch (status) {

	case OverlapPreviewStatus::Active:
		return "ACTIVE";

	case OverlapPreviewStatus::OutsideCage:
		return "OUTSIDE CAGE";

	default:
		return "POSITION IN NODE_2";
	}
}

string SingleParticleWorkspace::buildRuntimeObjectLine() const {
	if (subLinkPreviewActive()) {
		const auto& slot = m_subLinkSlots[m_selectedSubLink];
		if (!slot.enabled) return "SUB-LINK PREVIEW | NO ENABLED LINKS";
		if (!m_subLinkPreviewBase) return "SUB-LINK PREVIEW | NO BASE MESH (LOAD OR COMMIT BASE)";
		const auto& pose = m_subLinkPreviewPoses[m_selectedSubLink];
		const char* axis = !subLinkPreviewRowAvailable(m_subLinkPreviewMotionRow) ? "NONE" :
			slot.jointType == SubLinkJointType::Slide ? "SLIDE" :
			m_subLinkPreviewMotionRow == 2 ? "YAW" : m_subLinkPreviewMotionRow == 3 ? "ROLL" : "PITCH";
		char line[192];
		if (slot.jointType == SubLinkJointType::Slide)
			std::snprintf(line, sizeof(line), "%s | SLIDE %.3f | AXIS %s", subLinkName(m_selectedSubLink), pose.slide, axis);
		else if (slot.jointType == SubLinkJointType::Revolute)
			std::snprintf(line, sizeof(line), "%s | P/Y/R %.0f / %.0f / %.0f | AXIS %s", subLinkName(m_selectedSubLink),
				pose.rotationDegrees.x, pose.rotationDegrees.y, pose.rotationDegrees.z, axis);
		else std::snprintf(line, sizeof(line), "%s | FIXED JOINT", subLinkName(m_selectedSubLink));
		return line;
	}
	if (m_subLayer == SubLayer::SubLinkEdit) {
		const auto& slot = m_subLinkSlots[m_selectedSubLink];
		if (m_subLinkNode == SubLinkNode::JointOffset) {
			char line[160];
			std::snprintf(line, sizeof(line), "SUB-LINK: %s | JOINT: %s | OFFSET %.3f / %.3f / %.3f",
				subLinkName(m_selectedSubLink), subLinkJointTypeName(slot.jointType),
				slot.jointOffset.x, slot.jointOffset.y, slot.jointOffset.z);
			return line;
		}
		if (m_subLinkNode == SubLinkNode::MeshAttachment) {
			char line[256];
			const char* axis = slot.meshRotationAxis == ObjectRotationMode::Yaw ? "YAW" :
				slot.meshRotationAxis == ObjectRotationMode::Roll ? "ROLL" : "PITCH";
			std::snprintf(line, sizeof(line), "SUB-LINK: %s | MESH: %.35s | SCALE %.2fx | P/Y/R %.0f / %.0f / %.0f | AXIS %s",
				subLinkName(m_selectedSubLink), slot.attachmentMesh ? slot.attachmentMesh->name.c_str() : "NONE",
				slot.meshScale, slot.meshRotationDeg.x, slot.meshRotationDeg.y, slot.meshRotationDeg.z, axis);
			return line;
		}
		if (m_subLinkNode == SubLinkNode::ConfigureJoint) {
			std::string line = std::string("SUB-LINK: ") + subLinkName(m_selectedSubLink) +
				" | JOINT: " + subLinkJointTypeName(slot.jointType) + (slot.jointCommitted ? " [COMMITTED]" : " [EDITING]");
			if (m_subLinkEmitterPanel) {
				const auto& emitter = slot.emitters[slot.selectedEmitter];
				line += std::string(" | ") + subLinkEmitterName(slot.selectedEmitter) +
					" [" + (emitter.enabled ? subLinkEmitterTypeName(emitter.type) : "EMPTY") + "]";
			}
			return line;
		}
		return std::string("OBJECT: SINGLE_PARTICLE | SUB-LINK: ") +
			subLinkName(m_selectedSubLink) + (slot.enabled ? " [ENABLED]" : " [NONE]");
	}
	if (m_subLayer != SubLayer::VolumeRender) {
		return "OBJECT: SINGLE_PARTICLE";
	}

	char line[512];
	if (showingReference()) {
		const auto& current = comparison();
		std::snprintf(line, sizeof(line),
			"WORKING SCALE: %.2fx | REFERENCE: %.38s (1.00x) | %s | RAIL %.3f",
			current.workingScale, current.model->name.c_str(), voxelName(current.voxel), current.rail);
		return line;
	}

	const VolumeObjectState& state =
		getActiveVolumeState();

	// =========================================================
	// NODE 2 - OFFSET
	// =========================================================
	if (m_assemblyNode == AssemblyNode::OffsetObject) {

		const char* boundary =
			!m_volumeBoundarySensorReady
			? "CHECKING"
			: (m_volumeBoundaryUnsafeCount == 0 ? "SAFE": "CONTACT");

		snprintf(
			line,
			sizeof(line),

			"OBJECT: %s | "
			"OFFSET %.3f/%.3f/%.3f | "
			"VECTOR %s | "
			"INC %.3g | "
			"BOUNDARY %s:%u",

			volumePrimitiveName(),

			state.offsetX,
			state.offsetY,
			state.offsetZ,

			offsetVectorName(),

			m_offsetIncrement,

			boundary,
			m_volumeBoundaryUnsafeCount
		);

		return line;
	}

	// =========================================================
	// NODE 0 / NODE 1 / NODE 3
	// =========================================================
	snprintf(
		line,
		sizeof(line),

		"OBJECT: %s | "
		"MODE: %s | "
		"SCALE %s %.2f/%.2f/%.2f/%.2f | "
		"ROT %s %.0f/%.0f/%.0f | "
		"Deg %d",

		volumePrimitiveName(),
		objectTransformModeName(),

		objectEditModeName(),

		state.scaleWhole,
		state.scaleX,
		state.scaleY,
		state.scaleZ,

		objectRotationModeName(),

		state.pitchDeg,
		state.yawDeg,
		state.rollDeg,

		rotationIncrementDegrees()
	);

	return line;
}

string SingleParticleWorkspace::buildRuntimeHelpLine() const {
	switch (m_compareStage) {
	case CompareStage::ChooseAction: return "A/D: Select    E: Confirm    Q: Cancel";
	case CompareStage::Voxel: return "A/D: Select voxel    E: Browse models    Q: Load / Clear";
	case CompareStage::Picker: return "W/S: Select model    E: Preview    Q: Voxel selection";
	case CompareStage::Preview: return "TAB: Scale working object    E: Adjust distance    Q: Model list";
	case CompareStage::Scale: return "W/S: Scale working object (preview only)    TAB: Show panel    Q: Undo scale";
	case CompareStage::Distance: return "W/S: Closer / farther    E: Finish    Q: Undo distance";
	default: break;
	}
	if (m_subLayer == SubLayer::Reference) {

		if (m_subLayerPanelOpen) {

			return
				"TAB: Hide panel    "
				"W/S: Select item    "
				"A/D: Change value    "
				"E: Activate    "
				"Q: Back";
		}

		if (m_selectedParticle) {

			return
				"E: Deselect particle    "
				"TAB: Collision setup panel    "
				"Q: Back";
		}

		if (m_selectionArmed) {

			return
				"W/S: Move workplane    "
				"LMB: Select particle    "
				"E: Cancel selection mode    "
				"Q: Back";
		}

		return
			"E: Arm particle selection    "
			"Q: Back";
	}

	if (m_subLayer == SubLayer::ShapeEdit) {

		if (m_subLayerPanelOpen) {

			return
				"TAB: Hide panel    "
				"W/S: Select item    "
				"A/D: Change value    "
				"E: Activate    "
				"Q: Back";
		}

		return
			"TAB: Rendering setup panel    "
			"Q: Collision setup";
	}

	if (m_subLayer == SubLayer::SubLinkEdit) {
		if (m_subLinkNode == SubLinkNode::JointOffset) {
			if (!m_subLayerPanelOpen)
				return "TAB: Show joint offset panel    RMB: Menu    Q: Preview SUB-LINK";
			return "W/S: Select    A/D: Change value    E: Activate    TAB: Hide    Q: Preview SUB-LINK";
		}
		if (m_subLinkNode == SubLinkNode::MeshAttachment) {
			if (!m_subLayerPanelOpen)
				return "W/S: Scale    A/D: Rotate    TAB: Show mesh panel    RMB: Menu    Q: Joint offset";
			if (m_activePanelItem == 3)
				return "E: Select OBJ mesh    W/S: Select    Q: Joint offset";
			return "W/S: Select    A/D: Change value    E: Activate    TAB: Hide    Q: Joint offset";
		}
		if (m_subLinkNode == SubLinkNode::ConfigureJoint) {
			if (!m_subLayerPanelOpen) return "TAB: Show panel    RMB: Menu    Q: Back";
			if (m_subLinkEmitterPanel) {
				const auto& slot = m_subLinkSlots[m_selectedSubLink];
				if (m_activePanelItem >= 3 && m_activePanelItem <= 8 && !slot.emitters[slot.selectedEmitter].enabled)
					return "CREATE SELECTED EMITTER FIRST    W/S: Select    Q: Joint configuration";
				if (m_activePanelItem == 8) return "A/D: Type (one SPAWN and one THRUSTER per link)    Q: Back";
				return "W/S: Select    A/D: Change    E: Activate    TAB: Hide    Q: Joint configuration";
			}
			if (m_activePanelItem < subLinkJointLimitRowCount())
				return "E: Select * field    A/D: Change value    W/S: Select row    Q: Mesh attachment";
			return "W/S: Select    E: Activate    TAB: Hide    Q: Mesh attachment";
		}
		if (!m_subLayerPanelOpen)
			return "TAB: Show sub-link panel    RMB: Menu    Q: Render setup";
		if (m_activePanelItem == 3 && !m_subLinkSlots[m_selectedSubLink].enabled)
			return "CREATE SELECTED SUB-LINK FIRST    W/S: Select    Q: Back";
		if (m_activePanelItem == 4)
			return "E: Preview / Save SUB-LINK Assembly    W/S: Select    Q: Back";
		return "W/S: Select    A/D: Select link    E: Activate    TAB: Hide    Q: Back    RMB: Menu";
	}

	if (subLinkPreviewActive())
		return m_subLayerPanelOpen ? "W/S: Select    A/D: Jog    E: Activate / Reset    TAB: Hide    Q: Back"
			: "W/S: Select link    A/D: Jog    E: Reset    TAB: Panel    RMB: Menu    Q: Back";

	if (m_subLayer == SubLayer::VolumeRender) {
		if (referenceControlsActive())
			return "W/S: Select    E: Set up comparison    TAB: Hide    Q: Back";
		if (m_assemblyNode == AssemblyNode::Preview && !m_meshPreviewError.empty())
			return m_meshPreviewError + (m_subLayerPanelOpen ? "" : "    TAB: Show panel");
		if (m_subLayerPanelOpen)
			return "W/S: Select    A/D: Change    E: Activate    TAB: Hide    Q: Back    RMB: Menu";
		switch (m_assemblyNode) {
		case AssemblyNode::Preview:
			return "E: Run Marching Cubes    TAB: Show panel    Q: Render setup    RMB: Menu";
		case AssemblyNode::EditObject:
			return "W/S: Scale (1-4)    A/D: Rotate (5-7)    E: Offset    TAB: Panel    Q: Back";
		case AssemblyNode::OffsetObject:
			return "W/S: Move on " + std::string(offsetVectorName()) +
				"    E: Apply setup    TAB: Panel    Q: Edit    RMB: Menu";
		case AssemblyNode::ApplyToBase:
			return "E: Commit to base    TAB: Show panel    Q: Offset    RMB: Menu";
		default: break;
		}
	}

	return m_subLayerPanelOpen
		? "W/S: Select    E: Activate    TAB: Hide    Q: Preview    RMB: Menu"
		: "E: Collision setup    TAB: Save / Export panel    Q: Preview    RMB: Menu";
}

int SingleParticleWorkspace::rotationIncrementDegrees() const {

	static constexpr int steps[] = { 1, 20, 45, 90, 180 };

	const int count = static_cast<int>(sizeof(steps) /
		sizeof(steps[0]));

	const int index =
		(std::max)(0, std::min(count - 1, m_rotationIncrementIndex));

	return steps[index];
}

size_t SingleParticleWorkspace::getVolumeBytes() const {
	return static_cast<std::size_t>(m_volumeSize.x) *
		static_cast<std::size_t>(m_volumeSize.y) *
		static_cast<std::size_t>(m_volumeSize.z) * sizeof(float);
}

bool SingleParticleWorkspace::exportWorkingVolumeToHost(
	std::vector<float>& output) const {
	output.clear();
	if (!m_dWorkingVolume) return false;

	const std::size_t sampleCount =
		static_cast<std::size_t>(m_volumeSize.x) *
		static_cast<std::size_t>(m_volumeSize.y) *
		static_cast<std::size_t>(m_volumeSize.z);
	if (sampleCount == 0u) return false;

	output.resize(sampleCount);
	const cudaError_t copyStatus = cudaMemcpy(
		output.data(), m_dWorkingVolume, getVolumeBytes(), cudaMemcpyDeviceToHost);
	if (copyStatus != cudaSuccess) {
		std::printf("[SingleParticleWorkspace] Native volume export failed: %s\n",
			cudaGetErrorString(copyStatus));
		output.clear();
		return false;
	}
	threadSync();

	for (float sample : output) {
		if (!std::isfinite(sample)) {
			output.clear();
			return false;
		}
	}
	return true;
}

bool SingleParticleWorkspace::restoreCommittedVolumeFromHost(
	const std::vector<float>& input,
	const int3& sourceSize) {
	if (!m_dBaseVolume || !m_dWorkingVolume) return false;
	if (sourceSize.x != m_volumeSize.x ||
		sourceSize.y != m_volumeSize.y ||
		sourceSize.z != m_volumeSize.z) return false;

	const std::size_t expectedSamples =
		static_cast<std::size_t>(m_volumeSize.x) *
		static_cast<std::size_t>(m_volumeSize.y) *
		static_cast<std::size_t>(m_volumeSize.z);
	if (input.size() != expectedSamples) return false;
	for (float sample : input) if (!std::isfinite(sample)) return false;

	if (cudaMemcpy(m_dBaseVolume, input.data(), getVolumeBytes(),
		cudaMemcpyHostToDevice) != cudaSuccess) return false;
	if (cudaMemcpy(m_dWorkingVolume, input.data(), getVolumeBytes(),
		cudaMemcpyHostToDevice) != cudaSuccess) return false;

	if (m_dBrushVolume)
		clearVolumeKernelLauncher(m_dBrushVolume, m_volumeSize, 1.0e6f);
	if (m_dMirrorBrushVolume)
		clearVolumeKernelLauncher(m_dMirrorBrushVolume, m_volumeSize, 1.0e6f);
	threadSync();

	m_committedVolumeReady = true;
	m_hasCommittedGeometry = true;
	m_volumeDirty = false;
	m_volumeBoundarySensorReady = false;
	m_volumeBoundaryUnsafeCount = 0;
	clearSPOverlapPreviewStatus();
	return true;
}

SingleParticleWorkspace::VolumeObjectState&
SingleParticleWorkspace::activeVolumeState() {
	if (hasInjectionVoxelSelected() && isEditingInjectionVoxel1())
		return m_volume1State;
	return m_volume0State;
}

const SingleParticleWorkspace::VolumeObjectState&
SingleParticleWorkspace::activeVolumeState() const {
	if (hasInjectionVoxelSelected() && isEditingInjectionVoxel1())
		return m_volume1State;
	return m_volume0State;
}

const SingleParticleWorkspace::VolumeObjectState&
SingleParticleWorkspace::getActiveVolumeState() const {
	return activeVolumeState();
}

bool SingleParticleWorkspace::isInjectionBrushBaseSelected() const {
	return hasInjectionVoxelSelected() && isEditingInjectionVoxel1() &&
		getActiveVolumeState().primitive == VOLUME_PRIMITIVE_BASE;
}

SingleParticleWorkspace::VolumePrimitive
SingleParticleWorkspace::getResolvedVolumePrimitiveSelection() const {
	const VolumeObjectState& state = getActiveVolumeState();
	if (hasInjectionVoxelSelected() && isEditingInjectionVoxel1() &&
		state.primitive == VOLUME_PRIMITIVE_BASE) {
		if (!state.brushBaseReady ||
			state.brushBasePrimitive == VOLUME_PRIMITIVE_BASE)
			return VOLUME_PRIMITIVE_SPHERE;
		return state.brushBasePrimitive;
	}
	return state.primitive;
}

void SingleParticleWorkspace::resetVolumeState(
	VolumeObjectState& state,
	VolumePrimitive primitive) {
	state = VolumeObjectState{};
	state.primitive = primitive;
	state.brushBasePrimitive = primitive == VOLUME_PRIMITIVE_BASE
		? VOLUME_PRIMITIVE_SPHERE : primitive;
}

float SingleParticleWorkspace::getEffectiveVolumeScaleX() const {
	const VolumeObjectState& state = getActiveVolumeState();
	return state.scaleWhole * state.scaleX;
}

float SingleParticleWorkspace::getEffectiveVolumeScaleY() const {
	const VolumeObjectState& state = getActiveVolumeState();
	return state.scaleWhole * state.scaleY;
}

float SingleParticleWorkspace::getEffectiveVolumeScaleZ() const {
	const VolumeObjectState& state = getActiveVolumeState();
	return state.scaleWhole * state.scaleZ;
}

SingleParticleWorkspace::BasisVector
SingleParticleWorkspace::transformByBasis(
	const ObjectBasis& basis,
	const BasisVector& localVector) const {
	return {
		basis.xAxis.x * localVector.x + basis.yAxis.x * localVector.y +
			basis.zAxis.x * localVector.z,
		basis.xAxis.y * localVector.x + basis.yAxis.y * localVector.y +
			basis.zAxis.y * localVector.z,
		basis.xAxis.z * localVector.x + basis.yAxis.z * localVector.y +
			basis.zAxis.z * localVector.z
	};
}

SingleParticleWorkspace::BasisVector
SingleParticleWorkspace::rotateLocalVectorXYZ(
	const BasisVector& vector,
	float pitchDeg,
	float yawDeg,
	float rollDeg) const {
	constexpr float kDegToRad = 0.01745329251994329577f;
	const float pitch = pitchDeg * kDegToRad;
	const float yaw = yawDeg * kDegToRad;
	const float roll = rollDeg * kDegToRad;
	const float sp = std::sin(pitch), cp = std::cos(pitch);
	const float sy = std::sin(yaw), cy = std::cos(yaw);
	const float sr = std::sin(roll), cr = std::cos(roll);
	const BasisVector afterPitch{
		vector.x,
		cp * vector.y - sp * vector.z,
		sp * vector.y + cp * vector.z
	};
	const BasisVector afterYaw{
		cy * afterPitch.x + sy * afterPitch.z,
		afterPitch.y,
		-sy * afterPitch.x + cy * afterPitch.z
	};
	return {
		cr * afterYaw.x - sr * afterYaw.y,
		sr * afterYaw.x + cr * afterYaw.y,
		afterYaw.z
	};
}

SingleParticleWorkspace::ObjectBasis
SingleParticleWorkspace::orthonormalizeBasis(const ObjectBasis& basis) const {
	const auto dot = [](const BasisVector& a, const BasisVector& b) {
		return a.x * b.x + a.y * b.y + a.z * b.z;
	};
	const auto scale = [](const BasisVector& value, float amount) {
		return BasisVector{ value.x * amount, value.y * amount, value.z * amount };
	};
	const auto subtract = [](const BasisVector& a, const BasisVector& b) {
		return BasisVector{ a.x - b.x, a.y - b.y, a.z - b.z };
	};
	const auto cross = [](const BasisVector& a, const BasisVector& b) {
		return BasisVector{
			a.y * b.z - a.z * b.y,
			a.z * b.x - a.x * b.z,
			a.x * b.y - a.y * b.x
		};
	};
	const auto normalize = [&](const BasisVector& value) {
		const float lengthSquared = dot(value, value);
		if (lengthSquared <= 1.0e-12f) return BasisVector{};
		return scale(value, 1.0f / std::sqrt(lengthSquared));
	};

	BasisVector x = normalize(basis.xAxis);
	BasisVector y = normalize(subtract(basis.yAxis, scale(x, dot(basis.yAxis, x))));
	BasisVector z = normalize(cross(x, y));
	y = normalize(cross(z, x));
	return { x, y, z };
}

SingleParticleWorkspace::ObjectBasis
SingleParticleWorkspace::getEffectiveObjectBasis() const {
	const VolumeObjectState& state = activeVolumeState();
	const BasisVector localX = rotateLocalVectorXYZ(
		{ 1.0f, 0.0f, 0.0f }, state.pitchDeg, state.yawDeg, state.rollDeg);
	const BasisVector localY = rotateLocalVectorXYZ(
		{ 0.0f, 1.0f, 0.0f }, state.pitchDeg, state.yawDeg, state.rollDeg);
	const BasisVector localZ = rotateLocalVectorXYZ(
		{ 0.0f, 0.0f, 1.0f }, state.pitchDeg, state.yawDeg, state.rollDeg);
	return orthonormalizeBasis({
		transformByBasis(state.basis, localX),
		transformByBasis(state.basis, localY),
		transformByBasis(state.basis, localZ)
	});
}

int SingleParticleWorkspace::getInjectionVoxelDX() const {
	const int value = static_cast<int>(m_injectionVoxel);
	return value >= 0 && value < static_cast<int>(InjectionVoxel::Count)
		? kInjectionDirections[value].x : 0;
}

int SingleParticleWorkspace::getInjectionVoxelDY() const {
	const int value = static_cast<int>(m_injectionVoxel);
	return value >= 0 && value < static_cast<int>(InjectionVoxel::Count)
		? kInjectionDirections[value].y : 0;
}

int SingleParticleWorkspace::getInjectionVoxelDZ() const {
	const int value = static_cast<int>(m_injectionVoxel);
	return value >= 0 && value < static_cast<int>(InjectionVoxel::Count)
		? kInjectionDirections[value].z : 0;
}

void SingleParticleWorkspace::getMirroredInjectionDirection(
	int& dx, int& dy, int& dz) const {
	dx = -getInjectionVoxelDX();
	dy = -getInjectionVoxelDY();
	dz = -getInjectionVoxelDZ();
}

void SingleParticleWorkspace::cycleVolumePrimitiveSelection(int direction) {
	if (direction == 0) return;
	if (m_authoringSource == AuthoringSource::LoadedStaticMesh &&
		!m_loadedStaticMeshHasEditableVolume && isEditingInjectionVoxel0()) {
		m_volume0State.primitive = VOLUME_PRIMITIVE_BASE;
		return;
	}
	VolumeObjectState& state = activeVolumeState();
	state.primitive = cycleEnum(state.primitive,
		static_cast<int>(VolumePrimitive::Count), direction);
	markVolumeDirty();
}

void SingleParticleWorkspace::cycleInjectionVoxelSelection(int direction) {
	if (direction == 0) return;
	m_injectionVoxel = cycleEnum(m_injectionVoxel,
		static_cast<int>(InjectionVoxel::Count), direction);
	if (m_injectionVoxel == InjectionVoxel::None)
		m_editTarget = EditTarget::Volume0;
	m_injectionRailT = 0.0f;
	markVolumeDirty();
}

void SingleParticleWorkspace::cycleVolumeEditTarget(int direction) {
	m_editTarget = cycleEnum(m_editTarget,
		static_cast<int>(EditTarget::Count), direction);
	markVolumeDirty();
}

void SingleParticleWorkspace::cycleVolumeInjectionMode(int direction) {
	if (direction == 0) return;
	m_injectionMode = m_injectionMode == InjectionMode::Fuse
		? InjectionMode::Cut : InjectionMode::Fuse;
	markVolumeDirty();
}

void SingleParticleWorkspace::cycleMirrorMode(int direction) {
	if (direction == 0) return;
	m_mirrorMode = m_mirrorMode == MirrorMode::On
		? MirrorMode::None : MirrorMode::On;
	markVolumeDirty();
}

void SingleParticleWorkspace::cycleOffsetVector(int direction) {
	m_offsetVector = cycleEnum(m_offsetVector,
		static_cast<int>(OffsetVector::Count), direction);
}

void SingleParticleWorkspace::cycleOffsetIncrement(int direction) {
	static constexpr float values[] = {
		0.01f, 0.012f, 0.02f, 0.025f, 0.05f,
		0.10f, 0.12f, 0.20f, 0.25f, 0.50f
	};
	constexpr int count = static_cast<int>(sizeof(values) / sizeof(values[0]));
	if (direction < 0) m_offsetIncrementIndex =
		(m_offsetIncrementIndex + count - 1) % count;
	else if (direction > 0) m_offsetIncrementIndex =
		(m_offsetIncrementIndex + 1) % count;
	m_offsetIncrement = values[m_offsetIncrementIndex];
}

void SingleParticleWorkspace::cycleRotationIncrement(int direction) {
	constexpr int count = 5;
	if (direction < 0) m_rotationIncrementIndex =
		(m_rotationIncrementIndex + count - 1) % count;
	else if (direction > 0) m_rotationIncrementIndex =
		(m_rotationIncrementIndex + 1) % count;
}

void SingleParticleWorkspace::adjustInjectionRail(int direction) {
	if (direction == 0) return;
	m_injectionRailT += (direction < 0 ? -1.0f : 1.0f) * m_offsetIncrement;
	m_injectionRailT = (std::max)(0.0f, (std::min)(1.0f, m_injectionRailT));
	m_injectionRailT = std::round(m_injectionRailT * 1000000.0f) / 1000000.0f;
	markVolumeDirty();
}

void SingleParticleWorkspace::adjustObjectOffset(int direction) {
	if (direction == 0) return;
	VolumeObjectState& state = activeVolumeState();
	float* value = m_offsetVector == OffsetVector::Y ? &state.offsetY
		: m_offsetVector == OffsetVector::Z ? &state.offsetZ : &state.offsetX;
	*value += (direction < 0 ? -1.0f : 1.0f) * m_offsetIncrement;
	*value = std::round(*value * 1000000.0f) / 1000000.0f;
	if (std::fabs(*value) < 0.0000005f) *value = 0.0f;
	markVolumeDirty();
}

void SingleParticleWorkspace::adjustObjectScale(int direction) {
	if (direction == 0) return;
	VolumeObjectState& state = activeVolumeState();
	float* value = &state.scaleWhole;
	if (m_objectEditMode == ObjectEditMode::ScaleX) value = &state.scaleX;
	else if (m_objectEditMode == ObjectEditMode::ScaleY) value = &state.scaleY;
	else if (m_objectEditMode == ObjectEditMode::ScaleZ) value = &state.scaleZ;
	*value += direction < 0 ? -0.05f : 0.05f;
	*value = (std::max)(0.10f, *value);
	markVolumeDirty();
}

void SingleParticleWorkspace::adjustObjectRotation(int direction) {
	if (direction == 0) return;
	static constexpr float increments[] = { 1.0f, 20.0f, 45.0f, 90.0f, 180.0f };
	const float delta = increments[m_rotationIncrementIndex] *
		(direction < 0 ? -1.0f : 1.0f);
	VolumeObjectState& state = activeVolumeState();
	if (m_objectRotationMode == ObjectRotationMode::Yaw) state.yawDeg += delta;
	else if (m_objectRotationMode == ObjectRotationMode::Roll) state.rollDeg += delta;
	else state.pitchDeg += delta;
	markVolumeDirty();
}

void SingleParticleWorkspace::resetObjectOffset() {
	VolumeObjectState& state = activeVolumeState();
	state.offsetX = state.offsetY = state.offsetZ = 0.0f;
	markVolumeDirty();
}

void SingleParticleWorkspace::resetObjectScale() {
	VolumeObjectState& state = activeVolumeState();
	state.scaleWhole = state.scaleX = state.scaleY = state.scaleZ = 1.0f;
	markVolumeDirty();
}

void SingleParticleWorkspace::resetObjectRotation() {
	VolumeObjectState& state = activeVolumeState();
	state.pitchDeg = state.yawDeg = state.rollDeg = 0.0f;
	markVolumeDirty();
}

void SingleParticleWorkspace::commitObjectRotationToBasis() {
	VolumeObjectState& state = activeVolumeState();
	state.basis = getEffectiveObjectBasis();
	state.pitchDeg = state.yawDeg = state.rollDeg = 0.0f;
	m_objectTransformMode = ObjectTransformMode::Scale;
	markVolumeDirty();
}

void SingleParticleWorkspace::commitBrushBase() {
	if (!hasInjectionVoxelSelected() || !isEditingInjectionVoxel1()) {
		commitObjectRotationToBasis();
		return;
	}
	VolumeObjectState& state = m_volume1State;
	if (state.primitive != VOLUME_PRIMITIVE_BASE)
		state.brushBasePrimitive = state.primitive;
	else if (state.brushBasePrimitive == VOLUME_PRIMITIVE_BASE)
		state.brushBasePrimitive = VOLUME_PRIMITIVE_SPHERE;
	commitObjectRotationToBasis();
	state.primitive = VOLUME_PRIMITIVE_BASE;
	state.brushBaseReady = true;
	m_objectTransformMode = ObjectTransformMode::Scale;
	markVolumeDirty();
}

bool SingleParticleWorkspace::canApplyVolumeToBase() const {
	if (hasInjectionVoxelSelected() && m_injectionMode == InjectionMode::Cut)
		return true;
	return isSPVolumeBoundarySafe();
}

void SingleParticleWorkspace::finalizeCommittedBase() {
	m_nativeBaseEdited = true;
	m_assemblyNode = AssemblyNode::Preview;
	m_activePanelItem = 0;
	m_injectionVoxel = InjectionVoxel::None;
	m_editTarget = EditTarget::Volume0;
	m_mirrorMode = MirrorMode::None;
	m_objectEditMode = ObjectEditMode::ScaleWhole;
	m_objectRotationMode = ObjectRotationMode::Pitch;
	m_objectTransformMode = ObjectTransformMode::Scale;
	resetVolumeState(m_volume0State, VOLUME_PRIMITIVE_BASE);
	resetVolumeState(m_volume1State, VOLUME_PRIMITIVE_SPHERE);
	m_offsetVector = OffsetVector::X;
	m_injectionRailT = 0.0f;
	m_volumeBoundarySensorReady = false;
	m_volumeBoundaryUnsafeCount = 0;
	clearSPOverlapPreviewStatus();
	m_volumeDirty = true;
}

SingleParticleWorkspace::SPVolumeBasis
SingleParticleWorkspace::buildSPVolumeBasis(
	const SingleParticleWorkspace& workspace) const {
	const ObjectBasis basis = workspace.getEffectiveObjectBasis();
	return {
		make_float3(basis.xAxis.x, basis.xAxis.y, basis.xAxis.z),
		make_float3(basis.yAxis.x, basis.yAxis.y, basis.yAxis.z),
		make_float3(basis.zAxis.x, basis.zAxis.y, basis.zAxis.z)
	};
}

SingleParticleWorkspace::SPVolumeBasis
SingleParticleWorkspace::buildSPVolumeBasisFromState(
	const SingleParticleWorkspace& workspace,
	const VolumeObjectState& state) const {
	const BasisVector localX = workspace.rotateLocalVectorXYZ(
		{ 1.0f, 0.0f, 0.0f }, state.pitchDeg, state.yawDeg, state.rollDeg);
	const BasisVector localY = workspace.rotateLocalVectorXYZ(
		{ 0.0f, 1.0f, 0.0f }, state.pitchDeg, state.yawDeg, state.rollDeg);
	const BasisVector localZ = workspace.rotateLocalVectorXYZ(
		{ 0.0f, 0.0f, 1.0f }, state.pitchDeg, state.yawDeg, state.rollDeg);
	ObjectBasis basis{
		workspace.transformByBasis(state.basis, localX),
		workspace.transformByBasis(state.basis, localY),
		workspace.transformByBasis(state.basis, localZ)
	};
	basis = workspace.orthonormalizeBasis(basis);
	return {
		make_float3(basis.xAxis.x, basis.xAxis.y, basis.xAxis.z),
		make_float3(basis.yAxis.x, basis.yAxis.y, basis.yAxis.z),
		make_float3(basis.zAxis.x, basis.zAxis.y, basis.zAxis.z)
	};
}

void SingleParticleWorkspace::regenerateSPVolumeField(
	const SingleParticleWorkspace& workspace) {
	m_volumeBoundarySensorReady = false;
	if (!m_dWorkingVolume) return;
	if (!m_dBaseVolume) {
		if (!workspace.hasEditableVolumePrimitive())
			clearVolumeKernelLauncher(m_dWorkingVolume, m_volumeSize, 1.0e6f);
		else {
			const SPVolumeBasis basis = buildSPVolumeBasis(workspace);
			volumeKernelLauncher(m_dWorkingVolume, m_volumeSize,
				getSPVolumePrimitiveId(workspace),
				buildSPVolumePrimitiveParams(workspace),
				buildSPVolumeOffset(workspace),
				basis.xAxis, basis.yAxis, basis.zAxis);
		}
		threadSync();
	}
	else if (workspace.getVolumeAssemblyNode() == VOLUME_NODE_PREVIEW &&
		m_hasCommittedGeometry) {
		copyCommittedVolumeToPreview();
	}
	else {
		updateSPVolumePreview(workspace);
	}
	m_volumeDirty = false;
	updateSPVolumeBoundarySensor(0.0f, 0.0f);
}

void SingleParticleWorkspace::renderSPVolumeOrientationAxes(
	const SingleParticleWorkspace& workspace,
	float thetaRad,
	float phiRad) {
	if (!m_renderer) return;
	const ObjectBasis baked = workspace.getObjectBasis();
	const ObjectBasis effective = workspace.getEffectiveObjectBasis();
	EuclidRenderer::VolumeObjectBasis rendererBaked{
		glm::vec3(baked.xAxis.x, baked.xAxis.y, baked.xAxis.z),
		glm::vec3(baked.yAxis.x, baked.yAxis.y, baked.yAxis.z),
		glm::vec3(baked.zAxis.x, baked.zAxis.y, baked.zAxis.z)
	};
	EuclidRenderer::VolumeObjectBasis rendererEffective{
		glm::vec3(effective.xAxis.x, effective.xAxis.y, effective.xAxis.z),
		glm::vec3(effective.yAxis.x, effective.yAxis.y, effective.yAxis.z),
		glm::vec3(effective.zAxis.x, effective.zAxis.y, effective.zAxis.z)
	};
	EuclidRenderer::VolumeAxisGuideMode guide =
		EuclidRenderer::VOLUME_AXIS_GUIDE_DEFAULT;
	const bool editNode = workspace.isVolumeRenderSubLayer() &&
		workspace.getVolumeAssemblyNode() == VOLUME_NODE_EDIT_OBJECT;
	if (editNode && workspace.getObjectTransformMode() == TRANSFORM_SCALE) {
		if (workspace.getObjectEditMode() == EDIT_SCALE_X)
			guide = EuclidRenderer::VOLUME_AXIS_GUIDE_X;
		else if (workspace.getObjectEditMode() == EDIT_SCALE_Y)
			guide = EuclidRenderer::VOLUME_AXIS_GUIDE_Y;
		else if (workspace.getObjectEditMode() == EDIT_SCALE_Z)
			guide = EuclidRenderer::VOLUME_AXIS_GUIDE_Z;
	}
	else if (editNode && workspace.getObjectTransformMode() == TRANSFORM_ROTATION) {
		if (workspace.getObjectRotationMode() == ROTATE_YAW)
			guide = EuclidRenderer::VOLUME_AXIS_GUIDE_YAW;
		else if (workspace.getObjectRotationMode() == ROTATE_ROLL)
			guide = EuclidRenderer::VOLUME_AXIS_GUIDE_ROLL;
		else guide = EuclidRenderer::VOLUME_AXIS_GUIDE_PITCH;
	}
	m_renderer->displayVolumeOrientationAxes(thetaRad, phiRad, guide,
		rendererBaked, rendererEffective,
		workspace.getRotationPitchDeg(), workspace.getRotationYawDeg(),
		workspace.getRotationRollDeg());
}

void SingleParticleWorkspace::renderSPVolumeInjectionVoxelPreview(
	const SingleParticleWorkspace& workspace,
	float thetaRad,
	float phiRad,
	float zs) {
	if (!m_renderer) return;
	if (m_compareStage == CompareStage::Voxel) {
		const auto& d = kInjectionDirections[static_cast<int>(m_candidate.voxel)];
		m_renderer->displayVolumeInjectionVoxelPreview(thetaRad, phiRad, zs,
			m_volumeSize.x, 0.60f, d.x, d.y, d.z);
		return;
	}
	const bool selected = workspace.isVolumeRenderSubLayer() &&
		workspace.getVolumeAssemblyNode() == VOLUME_NODE_PREVIEW &&
		workspace.isSubLayerPanelOpen() &&
		workspace.getActiveSubLayerPanelItem() == PREVIEW_LIST_INJECTION_MODE;
	if (!selected) return;
	m_renderer->displayVolumeInjectionVoxelPreview(thetaRad, phiRad, zs,
		m_volumeSize.x, 0.55f, workspace.getInjectionVoxelDX(),
		workspace.getInjectionVoxelDY(), workspace.getInjectionVoxelDZ());
}

void SingleParticleWorkspace::renderSPVolumeInjectionEditTargetPreview(
	const SingleParticleWorkspace& workspace,
	float thetaRad,
	float phiRad,
	float zs) {
	if (!m_renderer) return;
	const bool overlap = isSPOverlapPreviewActive();
	const bool targetSelected = workspace.isVolumeRenderSubLayer() &&
		workspace.getVolumeAssemblyNode() == VOLUME_NODE_EDIT_OBJECT &&
		workspace.hasInjectionVoxelSelected() && workspace.isSubLayerPanelOpen() &&
		workspace.getActiveSubLayerPanelItem() == INJECTION_EDIT_LIST_TARGET;
	if (!overlap && !targetSelected && !workspace.isSPMirrorEnabled()) return;
	m_renderer->displayVolumeInjectionEditTargetPreview(thetaRad, phiRad, zs,
		m_volumeSize.x, 0.55f, workspace.getInjectionVoxelDX(),
		workspace.getInjectionVoxelDY(), workspace.getInjectionVoxelDZ(),
		workspace.isEditingInjectionVoxel1(), overlap);
	if (workspace.isSPMirrorEnabled()) {
		m_renderer->displaySPMirrorGuides(thetaRad, phiRad, zs, m_volumeSize.x,
			workspace.getInjectionVoxelDX(), workspace.getInjectionVoxelDY(),
			workspace.getInjectionVoxelDZ(), workspace.isEditingInjectionVoxel1(),
			overlap, workspace.getInjectionRailT(),
			workspace.getVolume1State().offsetX * 0.5f * m_volumeSize.x,
			workspace.getVolume1State().offsetY * 0.5f * m_volumeSize.y,
			workspace.getVolume1State().offsetZ * 0.5f * m_volumeSize.z);
	}
}

void SingleParticleWorkspace::renderSPVolumeTexture() {
	if (m_renderer) m_renderer->displayVolumeTexture();
}

void SingleParticleWorkspace::renderSPVolumeOffsetGrid(
	const SingleParticleWorkspace& workspace,
	float thetaRad,
	float phiRad,
	float zs) {
	if (!m_renderer || !workspace.isVolumeRenderSubLayer() ||
		workspace.getVolumeAssemblyNode() != VOLUME_NODE_OFFSET_OBJECT) return;

	const bool overlap = isSPOverlapPreviewActive();
	const bool targetSelected = workspace.hasInjectionVoxelSelected() &&
		workspace.isSubLayerPanelOpen() &&
		workspace.getActiveSubLayerPanelItem() == INJECTION_OFFSET_LIST_TARGET;
	if (overlap || targetSelected) {
		m_renderer->displayVolumeInjectionEditTargetPreview(
			thetaRad, phiRad, zs, m_volumeSize.x,
			overlap ? 0.55f : 0.48f,
			workspace.getInjectionVoxelDX(), workspace.getInjectionVoxelDY(),
			workspace.getInjectionVoxelDZ(), workspace.isEditingInjectionVoxel1(), overlap);
		if (workspace.isSPMirrorEnabled()) {
			m_renderer->displaySPMirrorGuides(thetaRad, phiRad, zs, m_volumeSize.x,
				workspace.getInjectionVoxelDX(), workspace.getInjectionVoxelDY(),
				workspace.getInjectionVoxelDZ(), workspace.isEditingInjectionVoxel1(),
				overlap, workspace.getInjectionRailT(),
				workspace.getVolume1State().offsetX * 0.5f * m_volumeSize.x,
				workspace.getVolume1State().offsetY * 0.5f * m_volumeSize.y,
				workspace.getVolume1State().offsetZ * 0.5f * m_volumeSize.z);
		}
		return;
	}

	EuclidRenderer::VolumeOffsetAxis axis = EuclidRenderer::VOLUME_OFFSET_AXIS_X;
	if (workspace.getOffsetVectorSelection() == OFFSET_VECTOR_Y)
		axis = EuclidRenderer::VOLUME_OFFSET_AXIS_Y;
	else if (workspace.getOffsetVectorSelection() == OFFSET_VECTOR_Z)
		axis = EuclidRenderer::VOLUME_OFFSET_AXIS_Z;
	m_renderer->displayVolumeOffsetGrid(thetaRad, phiRad, zs, m_volumeSize.x,
		axis, workspace.getOffsetIncrement(), workspace.getOffsetX(),
		workspace.getOffsetY(), workspace.getOffsetZ(),
		m_volumeBoundaryMaskCPU, m_volumeBoundaryFaceStride);

	const bool railSelected = workspace.hasInjectionVoxelSelected() &&
		workspace.isEditingInjectionVoxel0() && workspace.isSubLayerPanelOpen() &&
		workspace.getActiveSubLayerPanelItem() == INJECTION_OFFSET_LIST_RAIL;
	if (railSelected) {
		const VolumeObjectState& brush = workspace.getVolume1State();
		m_renderer->displayVolumeInjectionRailMarker(thetaRad, phiRad, zs,
			m_volumeSize.x, workspace.getInjectionVoxelDX(),
			workspace.getInjectionVoxelDY(), workspace.getInjectionVoxelDZ(),
			workspace.getInjectionRailT(), 1.0f,
			brush.offsetX * 0.5f * m_volumeSize.x,
			brush.offsetY * 0.5f * m_volumeSize.y,
			brush.offsetZ * 0.5f * m_volumeSize.z);
	}
	if (workspace.isSPMirrorEnabled()) {
		m_renderer->displaySPMirrorGuides(thetaRad, phiRad, zs, m_volumeSize.x,
			workspace.getInjectionVoxelDX(), workspace.getInjectionVoxelDY(),
			workspace.getInjectionVoxelDZ(), workspace.isEditingInjectionVoxel1(),
			false, workspace.getInjectionRailT(),
			workspace.getVolume1State().offsetX * 0.5f * m_volumeSize.x,
			workspace.getVolume1State().offsetY * 0.5f * m_volumeSize.y,
			workspace.getVolume1State().offsetZ * 0.5f * m_volumeSize.z);
	}
}

int SingleParticleWorkspace::getSPVolumePrimitiveId(
	const SingleParticleWorkspace& workspace) const {
	switch (workspace.getResolvedVolumePrimitiveSelection()) {
	case VOLUME_PRIMITIVE_BASE: return -1;
	case VOLUME_PRIMITIVE_SPHERE: return 0;
	case VOLUME_PRIMITIVE_TORUS: return 1;
	case VOLUME_PRIMITIVE_BLOCK: return 2;
	case VOLUME_PRIMITIVE_CYLINDER: return 3;
	case VOLUME_PRIMITIVE_CAPSULE: return 4;
	case VOLUME_PRIMITIVE_WEDGE: return 5;
	case VOLUME_PRIMITIVE_FRUSTUM: return 6;
	case VOLUME_PRIMITIVE_CONE: return 7;
	case VOLUME_PRIMITIVE_DELTA_WING: return 8;
	default: return -1;
	}
}

int SingleParticleWorkspace::getSPVolumePrimitiveIdFromState(
	const VolumeObjectState& state) const {
	VolumePrimitive primitive = state.primitive;
	if (primitive == VOLUME_PRIMITIVE_BASE) {
		primitive = state.brushBaseReady &&
			state.brushBasePrimitive != VOLUME_PRIMITIVE_BASE
			? state.brushBasePrimitive : VOLUME_PRIMITIVE_SPHERE;
	}
	switch (primitive) {
	case VOLUME_PRIMITIVE_SPHERE: return 0;
	case VOLUME_PRIMITIVE_TORUS: return 1;
	case VOLUME_PRIMITIVE_BLOCK: return 2;
	case VOLUME_PRIMITIVE_CYLINDER: return 3;
	case VOLUME_PRIMITIVE_CAPSULE: return 4;
	case VOLUME_PRIMITIVE_WEDGE: return 5;
	case VOLUME_PRIMITIVE_FRUSTUM: return 6;
	case VOLUME_PRIMITIVE_CONE: return 7;
	case VOLUME_PRIMITIVE_DELTA_WING: return 8;
	default: return 0;
	}
}

float3 SingleParticleWorkspace::buildSPVolumeOffset(
	const SingleParticleWorkspace& workspace) const {
	return make_float3(
		workspace.getOffsetX() * 0.5f * m_volumeSize.x,
		workspace.getOffsetY() * 0.5f * m_volumeSize.y,
		workspace.getOffsetZ() * 0.5f * m_volumeSize.z);
}

float3 SingleParticleWorkspace::buildSPVolumeOffsetFromState(
	const VolumeObjectState& state) const {
	return make_float3(
		state.offsetX * 0.5f * m_volumeSize.x,
		state.offsetY * 0.5f * m_volumeSize.y,
		state.offsetZ * 0.5f * m_volumeSize.z);
}

float3 SingleParticleWorkspace::buildSPVolumeRailBrushOffset(
	const SingleParticleWorkspace& workspace) const {
	const VolumeObjectState& brush = workspace.getVolume1State();
	const float railT = (std::max)(0.0f,
		(std::min)(1.0f, workspace.getInjectionRailT()));
	const float3 center = make_float3(
		workspace.getInjectionVoxelDX() * static_cast<float>(m_volumeSize.x),
		workspace.getInjectionVoxelDY() * static_cast<float>(m_volumeSize.y),
		workspace.getInjectionVoxelDZ() * static_cast<float>(m_volumeSize.z));
	const float3 local = buildSPVolumeOffsetFromState(brush);
	return make_float3(center.x * (1.0f - railT) + local.x,
		center.y * (1.0f - railT) + local.y,
		center.z * (1.0f - railT) + local.z);
}

float4 SingleParticleWorkspace::buildSPVolumePrimitiveParams(
	const SingleParticleWorkspace& workspace) const {
	VolumeObjectState state = workspace.getActiveVolumeState();
	state.primitive = workspace.getResolvedVolumePrimitiveSelection();
	return buildSPVolumePrimitiveParamsFromState(state);
}

float4 SingleParticleWorkspace::buildSPVolumePrimitiveParamsFromState(
	const VolumeObjectState& state) const {
	const float minDim = static_cast<float>((std::min)(m_volumeSize.x,
		(std::min)(m_volumeSize.y, m_volumeSize.z)));
	const float sx = state.scaleWhole * state.scaleX;
	const float sy = state.scaleWhole * state.scaleY;
	const float sz = state.scaleWhole * state.scaleZ;
	VolumePrimitive primitive = state.primitive;
	if (primitive == VOLUME_PRIMITIVE_BASE)
		primitive = state.brushBaseReady &&
			state.brushBasePrimitive != VOLUME_PRIMITIVE_BASE
			? state.brushBasePrimitive : VOLUME_PRIMITIVE_SPHERE;
	float4 param = make_float4(0.0f, 0.0f, 0.0f, 0.0f);
	switch (primitive) {
	case VOLUME_PRIMITIVE_TORUS:
		param.x = minDim * 0.30f * (0.5f * (sx + sy));
		param.y = minDim * 0.12f * sz;
		break;
	case VOLUME_PRIMITIVE_BLOCK:
	case VOLUME_PRIMITIVE_WEDGE:
		param.x = minDim * 0.42f * sx;
		param.y = minDim * 0.42f * sy;
		param.z = minDim * 0.42f * sz;
		break;
	case VOLUME_PRIMITIVE_CYLINDER:
		param.x = minDim * 0.32f * (0.5f * (sx + sy));
		param.z = minDim * 0.42f * sz;
		break;
	case VOLUME_PRIMITIVE_CAPSULE:
		param.x = minDim * 0.20f * (0.5f * (sx + sy));
		param.z = minDim * 0.26f * sz;
		break;
	case VOLUME_PRIMITIVE_CONE:
		param.x = minDim * 0.42f * (0.5f * (sx + sy));
		param.z = minDim * 0.46f * sz;
		break;
	case VOLUME_PRIMITIVE_DELTA_WING:
		param.x = minDim * 0.46f * sx;
		param.y = minDim * 0.46f * sy;
		param.z = minDim * 0.10f * sz;
		break;
	case VOLUME_PRIMITIVE_FRUSTUM:
		param.x = minDim * 0.42f * sx;
		param.y = minDim * 0.42f * sy;
		param.z = minDim * 0.42f * sz;
		param.w = 0.45f;
		break;
	default:
	case VOLUME_PRIMITIVE_SPHERE:
		param.x = minDim * 0.46f * sx;
		param.y = minDim * 0.46f * sy;
		param.z = minDim * 0.46f * sz;
		break;
	}
	return param;
}

void SingleParticleWorkspace::generateSPVolume0Field(
	const SingleParticleWorkspace& workspace,
	float* destination) {
	if (!destination) return;
	const VolumeObjectState& state = workspace.getVolume0State();
	const SPVolumeBasis basis = buildSPVolumeBasisFromState(workspace, state);
	const float3 offset = buildSPVolumeOffsetFromState(state);
	if (state.primitive == VOLUME_PRIMITIVE_BASE) {
		if (!m_hasCommittedGeometry || !m_dBaseVolume)
			clearVolumeKernelLauncher(destination, m_volumeSize, 1.0e6f);
		else
			transformVolumeFieldLauncher(m_dBaseVolume, destination, m_volumeSize,
				make_float3(state.scaleWhole * state.scaleX,
					state.scaleWhole * state.scaleY,
					state.scaleWhole * state.scaleZ),
				offset, basis.xAxis, basis.yAxis, basis.zAxis);
		return;
	}
	volumeKernelLauncher(destination, m_volumeSize,
		getSPVolumePrimitiveIdFromState(state),
		buildSPVolumePrimitiveParamsFromState(state), offset,
		basis.xAxis, basis.yAxis, basis.zAxis);
}

void SingleParticleWorkspace::generateSPVolume1BrushField(
	const SingleParticleWorkspace& workspace,
	float* destination) {
	if (!destination) return;
	if (!workspace.hasInjectionVoxelSelected()) {
		clearVolumeKernelLauncher(destination, m_volumeSize, 1.0e6f);
		return;
	}
	const VolumeObjectState& state = workspace.getVolume1State();
	const SPVolumeBasis basis = buildSPVolumeBasisFromState(workspace, state);
	volumeKernelLauncher(destination, m_volumeSize,
		getSPVolumePrimitiveIdFromState(state),
		buildSPVolumePrimitiveParamsFromState(state),
		buildSPVolumeRailBrushOffset(workspace),
		basis.xAxis, basis.yAxis, basis.zAxis);
}

void SingleParticleWorkspace::generateSPVolume1MirroredBrushField(
	const SingleParticleWorkspace& workspace,
	float* destination) {
	if (!destination) return;
	if (!workspace.isSPMirrorEnabled()) {
		clearVolumeKernelLauncher(destination, m_volumeSize, 1.0e6f);
		return;
	}
	const VolumeObjectState& state = workspace.getVolume1State();
	const SPVolumeBasis basis = buildSPVolumeBasisFromState(workspace, state);
	const float3 railBrushOffset = buildSPVolumeRailBrushOffset(workspace);
	int dx = 0;
	int dy = 0;
	int dz = 0;
	workspace.getMirroredInjectionDirection(dx, dy, dz);
	const float3 planeNormal = make_float3(
		static_cast<float>(-dx), static_cast<float>(-dy),
		static_cast<float>(-dz));
	mirroredVolumeKernelLauncher(destination, m_volumeSize,
		getSPVolumePrimitiveIdFromState(state),
		buildSPVolumePrimitiveParamsFromState(state), railBrushOffset,
		basis.xAxis, basis.yAxis, basis.zAxis, planeNormal);
}

void SingleParticleWorkspace::updateSPVolumePreview(
	const SingleParticleWorkspace& workspace) {
	m_volumeBoundarySensorReady = false;
	if (!m_dWorkingVolume || !m_dBaseVolume) return;
	if (!m_committedVolumeReady) clearSPCommittedVolume();
	const SPVolumeBasis basis = buildSPVolumeBasis(workspace);
	const bool baseSelected = workspace.getVolumePrimitiveSelection() ==
		VOLUME_PRIMITIVE_BASE && !workspace.isInjectionBrushBaseSelected();
	if (baseSelected) {
		if (!m_hasCommittedGeometry)
			clearVolumeKernelLauncher(m_dWorkingVolume, m_volumeSize, 1.0e6f);
		else
			transformVolumeFieldLauncher(m_dBaseVolume, m_dWorkingVolume,
				m_volumeSize, make_float3(workspace.getEffectiveVolumeScaleX(),
					workspace.getEffectiveVolumeScaleY(),
					workspace.getEffectiveVolumeScaleZ()),
				buildSPVolumeOffset(workspace), basis.xAxis, basis.yAxis, basis.zAxis);
		threadSync();
		m_volumeDirty = false;
		return;
	}
	volumeKernelLauncher(m_dWorkingVolume, m_volumeSize,
		getSPVolumePrimitiveId(workspace), buildSPVolumePrimitiveParams(workspace),
		buildSPVolumeOffset(workspace), basis.xAxis, basis.yAxis, basis.zAxis);
	threadSync();
	m_volumeDirty = false;
}

void SingleParticleWorkspace::copyCommittedVolumeToPreview() {
	m_volumeBoundarySensorReady = false;
	if (!m_dBaseVolume || !m_dWorkingVolume) return;
	cudaMemcpy(m_dWorkingVolume, m_dBaseVolume, getVolumeBytes(),
		cudaMemcpyDeviceToDevice);
	threadSync();
	m_volumeDirty = false;
}

void SingleParticleWorkspace::clearSPCommittedVolume() {
	if (!m_dBaseVolume) return;
	clearVolumeKernelLauncher(m_dBaseVolume, m_volumeSize, 1.0e6f);
	threadSync();
	m_committedVolumeReady = true;
	m_hasCommittedGeometry = false;
	m_volumeDirty = true;
	m_volumeBoundarySensorReady = false;
}

bool SingleParticleWorkspace::initializeSPVolumeBoundarySensor() {
	if (m_volumeSize.x <= 0 || m_volumeSize.y <= 0 || m_volumeSize.z <= 0)
		return false;
	const unsigned int faceStride = getVolumeBoundaryFaceStride(m_volumeSize);
	const std::size_t maskBytes = getVolumeBoundaryMaskBytes(m_volumeSize);
	if (faceStride == 0 || maskBytes == 0) return false;
	const bool valid = m_dVolumeBoundaryMask && m_dVolumeBoundaryUnsafeCount &&
		m_dVolumeInsideSampleCount && m_volumeBoundaryFaceStride == faceStride &&
		m_volumeBoundaryMaskCPU.size() == maskBytes;
	if (valid) return true;
	releaseSPVolumeBoundarySensor();
	allocateArray(reinterpret_cast<void**>(&m_dVolumeBoundaryMask), maskBytes);
	allocateArray(reinterpret_cast<void**>(&m_dVolumeBoundaryUnsafeCount),
		sizeof(unsigned int));
	allocateArray(reinterpret_cast<void**>(&m_dVolumeInsideSampleCount),
		sizeof(unsigned int));
	if (!m_dVolumeBoundaryMask || !m_dVolumeBoundaryUnsafeCount ||
		!m_dVolumeInsideSampleCount) {
		releaseSPVolumeBoundarySensor();
		return false;
	}
	m_volumeBoundaryMaskCPU.assign(maskBytes, static_cast<unsigned char>(0));
	m_volumeBoundaryFaceStride = faceStride;
	m_volumeBoundaryUnsafeCount = 0;
	m_volumeBoundarySensorReady = false;
	return true;
}

bool SingleParticleWorkspace::updateSPVolumeBoundarySensor(
	float isoValue,
	float safetyBand) {
	return classifySPVolumeBoundaryForSource(
		m_dWorkingVolume, isoValue, safetyBand);
}

bool SingleParticleWorkspace::classifySPVolumeBoundaryForSource(
	const float* source,
	float isoValue,
	float safetyBand) {
	return classifySPVolumeBoundaryForSource(source, isoValue, safetyBand,
		m_volumeBoundarySensorReady, m_volumeBoundaryUnsafeCount,
		nullptr, &m_volumeBoundaryMaskCPU);
}

bool SingleParticleWorkspace::classifySPVolumeBoundaryForSource(
	const float* source,
	float isoValue,
	float safetyBand,
	bool& sensorReady,
	unsigned int& unsafeCount,
	unsigned int* insideSampleCount,
	std::vector<unsigned char>* boundaryMaskCPU) {
	sensorReady = false;
	unsafeCount = 0;
	if (insideSampleCount) *insideSampleCount = 0;
	if (!source || !initializeSPVolumeBoundarySensor()) return false;
	const std::size_t maskBytes = getVolumeBoundaryMaskBytes(m_volumeSize);
	if (maskBytes == 0) return false;
	if (boundaryMaskCPU && boundaryMaskCPU->size() != maskBytes)
		boundaryMaskCPU->assign(maskBytes, static_cast<unsigned char>(0));
	classifyVolumeBoundaryLauncher(source, m_dVolumeBoundaryMask,
		m_dVolumeBoundaryUnsafeCount,
		insideSampleCount ? m_dVolumeInsideSampleCount : nullptr,
		m_volumeSize, isoValue, safetyBand);
	threadSync();
	copyArrayFromDevice(&unsafeCount, m_dVolumeBoundaryUnsafeCount, nullptr,
		static_cast<int>(sizeof(unsigned int)));
	if (insideSampleCount)
		copyArrayFromDevice(insideSampleCount, m_dVolumeInsideSampleCount, nullptr,
			static_cast<int>(sizeof(unsigned int)));
	if (boundaryMaskCPU && unsafeCount == 0)
		std::fill(boundaryMaskCPU->begin(), boundaryMaskCPU->end(),
			static_cast<unsigned char>(0));
	else if (boundaryMaskCPU)
		copyArrayFromDevice(boundaryMaskCPU->data(), m_dVolumeBoundaryMask,
			nullptr, static_cast<int>(maskBytes));
	sensorReady = true;
	return true;
}

void SingleParticleWorkspace::updateSPOverlapPreviewStatus(
	const SingleParticleWorkspace& workspace) {
	clearSPOverlapPreviewStatus();
	const bool context = workspace.isVolumeRenderSubLayer() &&
		workspace.hasInjectionVoxelSelected() && m_dBrushVolume &&
		(workspace.getVolumeAssemblyNode() == VOLUME_NODE_EDIT_OBJECT ||
			workspace.getVolumeAssemblyNode() == VOLUME_NODE_OFFSET_OBJECT);
	if (!context) return;
	generateSPVolume1BrushField(workspace, m_dBrushVolume);
	if (workspace.isSPMirrorEnabled())
		generateSPVolume1MirroredBrushField(workspace, m_dMirrorBrushVolume);
	threadSync();
	classifySPVolumeBoundaryForSource(m_dBrushVolume, 0.0f, 0.0f,
		m_spOverlapPreviewSensorReady, m_spOverlapPreviewUnsafeCount,
		&m_spOverlapPreviewInsideSampleCount, nullptr);
	m_spOverlapPreviewMirrorRequired = workspace.isSPMirrorEnabled();
	if (m_spOverlapPreviewMirrorRequired && m_dMirrorBrushVolume) {
		generateSPVolume1MirroredBrushField(workspace, m_dMirrorBrushVolume);
		threadSync();
		classifySPVolumeBoundaryForSource(m_dMirrorBrushVolume, 0.0f, 0.0f,
			m_spMirrorOverlapPreviewSensorReady,
			m_spMirrorOverlapPreviewUnsafeCount,
			&m_spMirrorOverlapPreviewInsideSampleCount, nullptr);
	}
}

void SingleParticleWorkspace::clearSPOverlapPreviewStatus() {
	m_spOverlapPreviewSensorReady = false;
	m_spOverlapPreviewUnsafeCount = 0;
	m_spOverlapPreviewInsideSampleCount = 0;
	m_spMirrorOverlapPreviewSensorReady = false;
	m_spMirrorOverlapPreviewUnsafeCount = 0;
	m_spMirrorOverlapPreviewInsideSampleCount = 0;
	m_spOverlapPreviewMirrorRequired = false;
}

void SingleParticleWorkspace::releaseSPVolumeBoundarySensor() {
	if (m_dVolumeBoundaryMask) freeArray(m_dVolumeBoundaryMask);
	if (m_dVolumeBoundaryUnsafeCount) freeArray(m_dVolumeBoundaryUnsafeCount);
	if (m_dVolumeInsideSampleCount) freeArray(m_dVolumeInsideSampleCount);
	m_dVolumeBoundaryMask = nullptr;
	m_dVolumeBoundaryUnsafeCount = nullptr;
	m_dVolumeInsideSampleCount = nullptr;
	m_volumeBoundaryMaskCPU.clear();
	m_volumeBoundaryFaceStride = 0;
	m_volumeBoundaryUnsafeCount = 0;
	m_volumeBoundarySensorReady = false;
	clearSPOverlapPreviewStatus();
}

void SingleParticleWorkspace::markSPVolumeBoundarySafe() {
	m_volumeBoundarySensorReady = true;
	m_volumeBoundaryUnsafeCount = 0;
	std::fill(m_volumeBoundaryMaskCPU.begin(), m_volumeBoundaryMaskCPU.end(),
		static_cast<unsigned char>(0));
}

bool SingleParticleWorkspace::renderSPVolumeToPBO(
	const SingleParticleWorkspace& workspace,
	int renderMethod,
	int viewportW,
	int viewportH,
	float thetaRad,
	float phiRad,
	float zs,
	float threshold,
	float sliceDistance) {
	if (!m_dWorkingVolume || !m_cudaPboResourceSlot ||
		!(*m_cudaPboResourceSlot)) return false;

	updateSPOverlapPreviewStatus(workspace);
	const bool sharedOverlap = isSPOverlapPreviewActive();
	const bool legacyRailPreview = workspace.hasInjectionVoxelSelected() &&
		m_dBrushVolume && workspace.isVolumeRenderSubLayer() &&
		workspace.getVolumeAssemblyNode() == VOLUME_NODE_OFFSET_OBJECT &&
		workspace.isEditingInjectionVoxel0();
	const bool twoPass = sharedOverlap || legacyRailPreview;
	if (twoPass) {
		generateSPVolume0Field(workspace, m_dWorkingVolume);
		if (legacyRailPreview) {
			if (workspace.getVolumeInjectionMode() == VOLUME_CUT)
				markSPVolumeBoundarySafe();
			else classifySPVolumeBoundaryForSource(
				m_dBrushVolume, 0.0f, 0.0f);
		}
		m_volumeDirty = false;
	}
	else if (m_volumeDirty) {
		regenerateSPVolumeField(workspace);
	}

	uchar4* output = reinterpret_cast<uchar4*>(
		mapGLBufferObject(m_cudaPboResourceSlot));
	if (!output) return false;
	float mainR = 1.0f, mainG = 0.0f, mainB = 0.0f;
	if (sharedOverlap && workspace.isEditingInjectionVoxel1()) {
		mainR = 0.34f; mainG = 0.025f; mainB = 0.015f;
	}
	const bool standaloneCut = !twoPass && workspace.hasInjectionVoxelSelected() &&
		workspace.isEditingInjectionVoxel1() &&
		workspace.getVolumeInjectionMode() == VOLUME_CUT;
	if (standaloneCut) {
		mainR = 0.05f; mainG = 0.28f; mainB = 1.0f;
	}
	const bool compare = m_pboHasDepth && showingReference();
	float* depth = compare
		? reinterpret_cast<float*>(output + static_cast<size_t>(viewportW) * viewportH) : nullptr;
	kernelLauncher(output, m_dWorkingVolume, viewportW, viewportH,
		m_volumeSize, renderMethod, zs, thetaRad, phiRad, threshold,
		sliceDistance, mainR, mainG, mainB, depth, compare ? comparison().workingScale : 1.0f);

	if (twoPass) {
		float brushR = 1.0f, brushG = 0.0f, brushB = 0.0f;
		if (workspace.isSPMirrorEnabled()) {
			brushR = 1.0f; brushG = 0.34f; brushB = 0.02f;
		}
		else if (workspace.getVolumeInjectionMode() == VOLUME_CUT) {
			brushR = 0.05f; brushG = 0.28f; brushB = 1.0f;
		}
		const float alpha = sharedOverlap
			? (workspace.isEditingInjectionVoxel1() ? 0.92f : 0.30f) : 0.78f;
		kernelOverlayLauncher(output, m_dBrushVolume, viewportW, viewportH,
			m_volumeSize, renderMethod, zs, thetaRad, phiRad, threshold,
			sliceDistance, brushR, brushG, brushB, alpha);
		if (workspace.isSPMirrorEnabled() && m_dMirrorBrushVolume)
			kernelOverlayLauncher(output, m_dMirrorBrushVolume,
				viewportW, viewportH, m_volumeSize, renderMethod, zs,
				thetaRad, phiRad, threshold, sliceDistance,
				0.05f, 0.88f, 1.0f, alpha);
	}
	unmapGLBufferObject(*m_cudaPboResourceSlot);
	return true;
}

bool SingleParticleWorkspace::commitSPWorkingVolume(
	const SingleParticleWorkspace& workspace) {
	if (!m_dBaseVolume || !m_dWorkingVolume) return false;
	if (workspace.hasInjectionVoxelSelected())
		return commitSPInjectionBoolean(workspace);
	const bool baseSelected = workspace.getVolumePrimitiveSelection() ==
		VOLUME_PRIMITIVE_BASE;
	if (baseSelected && !m_hasCommittedGeometry) return false;
	updateSPVolumePreview(workspace);
	if (!updateSPVolumeBoundarySensor(0.0f, 0.0f) ||
		!isSPVolumeBoundarySafe()) return false;
	cudaMemcpy(m_dBaseVolume, m_dWorkingVolume, getVolumeBytes(),
		cudaMemcpyDeviceToDevice);
	threadSync();
	m_committedVolumeReady = true;
	m_hasCommittedGeometry = true;
	m_volumeDirty = false;
	return true;
}

bool SingleParticleWorkspace::commitSPInjectionBoolean(
	const SingleParticleWorkspace& workspace) {
	if (!m_dBaseVolume || !m_dWorkingVolume || !m_dBrushVolume ||
		(workspace.isSPMirrorEnabled() && !m_dMirrorBrushVolume) ||
		!workspace.hasInjectionVoxelSelected() || !m_hasCommittedGeometry)
		return false;
	generateSPVolume1BrushField(workspace, m_dBrushVolume);
	if (workspace.isSPMirrorEnabled())
		generateSPVolume1MirroredBrushField(workspace, m_dMirrorBrushVolume);
	threadSync();
	if (workspace.getVolumeInjectionMode() == VOLUME_CUT)
		markSPVolumeBoundarySafe();
	else {
		if (!classifySPVolumeBoundaryForSource(
			m_dBrushVolume, 0.0f, 0.0f) || !isSPVolumeBoundarySafe())
			return false;
		if (workspace.isSPMirrorEnabled()) {
			bool ready = false;
			unsigned int unsafe = 0;
			unsigned int inside = 0;
			if (!classifySPVolumeBoundaryForSource(m_dMirrorBrushVolume,
				0.0f, 0.0f, ready, unsafe, &inside, nullptr) ||
				!ready || unsafe != 0 || inside == 0) {
				m_volumeBoundarySensorReady = ready;
				m_volumeBoundaryUnsafeCount += unsafe;
				return false;
			}
		}
	}
	const int op = workspace.getVolumeInjectionMode() == VOLUME_CUT ? 1 : 0;
	if (workspace.isSPMirrorEnabled()) {
		composeVolumeFieldsLauncher(m_dBrushVolume, m_dMirrorBrushVolume,
			m_dMirrorBrushVolume, m_volumeSize, 0);
		composeVolumeFieldsLauncher(m_dBaseVolume, m_dMirrorBrushVolume,
			m_dWorkingVolume, m_volumeSize, op);
	}
	else {
		composeVolumeFieldsLauncher(m_dBaseVolume, m_dBrushVolume,
			m_dWorkingVolume, m_volumeSize, op);
	}
	threadSync();
	cudaMemcpy(m_dBaseVolume, m_dWorkingVolume, getVolumeBytes(),
		cudaMemcpyDeviceToDevice);
	threadSync();
	clearVolumeKernelLauncher(m_dBrushVolume, m_volumeSize, 1.0e6f);
	if (m_dMirrorBrushVolume)
		clearVolumeKernelLauncher(m_dMirrorBrushVolume, m_volumeSize, 1.0e6f);
	threadSync();
	m_committedVolumeReady = true;
	m_hasCommittedGeometry = true;
	m_volumeDirty = false;
	return true;
}
