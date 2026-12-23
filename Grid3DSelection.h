#ifndef GRID_3D_SELECTION_H
#define GRID_3D_SELECTION_H

#include "TheArbiter.h"
#include "WorkspacePresentation.h"

#include <array>

namespace vitru {
	// The selector is cyclic. The enum also contains workspaces in other domains.
	inline constexpr std::array<TheArbiter::WorkspaceId, 3> kGrid3DOrder{
		TheArbiter::WorkspaceId::GRAPH_3D,
		TheArbiter::WorkspaceId::SINGLE_PARTICLE_MCAD,
		TheArbiter::WorkspaceId::LINKED_PARTICLES_MCAD
	};

	inline bool cycleGrid3DWorkspace(TheArbiter& arbiter, int direction) {
		if (!arbiter.isDomainSelection() || direction == 0 ||
			arbiter.getWorkspaceDomain() != TheArbiter::WorkspaceDomain::GRID_3D)
			return false;

		const int count = static_cast<int>(kGrid3DOrder.size());

		for (int i = 0; i < count; i++) {
			if (arbiter.getActiveWorkspace() == kGrid3DOrder[i]) {

				const int step = direction < 0
					? -1
					: 1;

				arbiter.setActiveWorkspace(kGrid3DOrder[(i + step + count) % count]);
				return true;
			}
		}
		return false;
	}

	inline bool handleGrid3DSelection(TheArbiter* arbiter, WorkspaceInputAction action) {
		if (!arbiter || !arbiter->isDomainSelection() ||
			arbiter->getWorkspaceDomain() != TheArbiter::WorkspaceDomain::GRID_3D)
			return false;

		switch (action) {
		case WorkspaceInputAction::Decrease: return cycleGrid3DWorkspace(*arbiter, -1);
		case WorkspaceInputAction::Increase: return cycleGrid3DWorkspace(*arbiter, +1);
			arbiter->requestReturnToGlobalShell(TheArbiter::WorkspaceDomain::GRID_3D);
			return true;
		default: return false;
		}
	}

	inline WorkspacePresentation grid3DSelectionPanel(const std::string& mode, bool selected = true) {
		WorkspacePresentation panel;
		panel.panelVisible = true;
		panel.workspaceName = "LAYER 1 -> GRID_3D WORKSPACE CONFIGURATION";
		panel.layerLabel = "MODE: " + mode;
		WorkspacePanelSection section;
		section.rows.push_back({ "[1]: GRID_3D SELECTION", mode, true, selected });
		panel.sections.push_back(section);
		panel.footerLine1 = "A / D: Change workspace";
		panel.footerLine2 = "Q: Return to global shell";
		return panel;
	}

} // namespace vitru
#endif
