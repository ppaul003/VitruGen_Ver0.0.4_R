#ifndef WORKSPACE_GRID_H
#define WORKSPACE_GRID_H

#include <array>

namespace vitru {

	struct WorkspaceGrid {
		int boxSize;
		int dimension;
		int majorEvery;

		constexpr bool available() const { return dimension > 0; }

		constexpr float origin() const {
			return -0.5f * boxSize;
		}

		constexpr float cellSize() const {
			return dimension > 0
				? static_cast<float>(boxSize) / dimension
				: 0.f;
		}
	};

	inline constexpr WorkspaceGrid kWorkspaceGrid {
		4, 64, 8
	};

	// OpenGL space only. The disabled size is selectable but never committed.
	inline constexpr std::array<WorkspaceGrid, 5> kBoxPresets{{
		{2, 0, 0}, kWorkspaceGrid, {8, 64, 8}, {16, 128, 16}, {32, 128, 16}
	}};

	inline constexpr WorkspaceGrid cycleBoxPreset(WorkspaceGrid current, int direction) {
		if (direction == 0) return current;
		const int step = direction < 0 ? -1 : 1;
		const int count = static_cast<int>(kBoxPresets.size());
		for (int i = 0; i < count; ++i) {
			if (kBoxPresets[i].boxSize == current.boxSize)
				return kBoxPresets[(i + step + count) % count];
		}
		return kWorkspaceGrid;
	}

} // namespace vitru

#endif
