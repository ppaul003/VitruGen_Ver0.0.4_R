#ifndef GLOBAL_ILLUMINATION_H
#define GLOBAL_ILLUMINATION_H

#include <cmath>
#include <glm/vec3.hpp>

namespace vitru {

// The ring starts in XY, hinged on X. Positive tilt carries +Y toward +Z.
// The marker and shaders share a world-space vector from the origin TO the light.
struct GlobalIllumination {
	int tiltDeg = 45;
	int angleDeg = 45;

	static int wrap(int degrees) {
		return (degrees % 360 + 360) % 360;
	}

	glm::vec3 pointOnRing(float degrees) const {
		constexpr float toRad = 0.01745329251994329577f;
		const float tilt = tiltDeg * toRad;
		const float a = degrees * toRad;
		return { std::cos(a), std::sin(a) * std::cos(tilt), std::sin(a) * std::sin(tilt) };
	}

	glm::vec3 direction() const { return pointOnRing(static_cast<float>(angleDeg)); }
};

} // namespace vitru

#endif
