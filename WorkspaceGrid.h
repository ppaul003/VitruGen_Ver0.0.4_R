#ifndef WORKSPACE_GRID_H
#define WORKSPACE_GRID_H

#include <array>

namespace vitru {

	struct WorkspaceGrid {
		int boxSize;
		int dimension;
		int majorEvery;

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

	inline constexpr std::array<int, 4> kBoxSizes{
		2, kWorkspaceGrid.boxSize, 8, 16
	};

	inline constexpr int cycleBoxSize(int current, int direction) {
		if (direction == 0) return current;

		const int step = direction < 0
			? -1
			: 1;

		const int count = static_cast<int>(kBoxSizes.size());

		for (int i = 0; i < count; i++) {
			if (kBoxSizes[i] == current)
				return kBoxSizes[(i + step + count) % count];
		}

		return kWorkspaceGrid.boxSize;
	}

} // namespace vitru

#endif
