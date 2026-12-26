#include "StaticParticleAssetIO.h"

#include "AssetPathResolver.h"
#include "MeshUVGenerator.h"
#include "ObjMtlImporter.h"
#include "PngImage.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <unordered_map>
#include <set>
#include <sstream>

namespace vitru {
namespace fs = std::filesystem;
namespace {

void setError(std::string* error, const std::string& value) { if (error) *error = value; }
std::string forward(const fs::path& path) { return path.generic_string(); }
std::string lowerText(std::string value) {
	std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
		return static_cast<char>(std::tolower(c));
	});
	return value;
}

bool safeGeneratedPath(const fs::path& path, const fs::path& root) {
	std::error_code error;
	const fs::path parent = fs::weakly_canonical(path.parent_path(), error);
	const fs::path canonicalRoot = fs::weakly_canonical(root, error);
	if (error || parent.empty() || canonicalRoot.empty()) return false;
	const std::string p = parent.generic_string(), r = canonicalRoot.generic_string();
	return p.size() >= r.size() && std::equal(r.begin(), r.end(), p.begin(), [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); });
}

bool writeReport(const fs::path& path, const StaticParticleAsset& asset, const std::vector<std::string>& warnings) {
	std::ofstream output(path, std::ios::trunc); if (!output) return false;
	output << "VITRUGEN STATIC PARTICLE ASSET SAVE REPORT\n\n";
	output << "Asset: " << asset.name << "\n";
	output << "Vertices: " << asset.mesh.positions.size() << "\n";
	output << "Triangles: " << asset.mesh.triangleCount() << "\n";
	output << "Materials: " << asset.materials.size() << "\n";
	output << "Textures: " << asset.textures.size() << "\n";
	output << "TEXCOORD_0: " << (asset.mesh.uvs.size() == asset.mesh.positions.size() ? "YES" : "NO") << "\n";
	output << "Volumetric source available: " << (asset.volumetricSource.available ? "YES" : "NO") << "\n";
	if (!warnings.empty()) { output << "\nWarnings:\n"; for (const std::string& warning : warnings) output << "- " << warning << "\n"; }
	return output.good();
}

bool writeFloat32Volume(
	const fs::path& path,
	const VolumetricSourceMetadata& volume,
	std::string* error) {

	if (!volume.available) {
		setError(
			error,
			"Cannot write an unavailable volumetric source."
		);
		return false;
	}

	const std::size_t expectedSamples =
		volume.expectedSampleCount();

	if (expectedSamples == 0u) {
		setError(
			error,
			"Volumetric source dimensions are invalid."
		);
		return false;
	}

	if (volume.samples.size() != expectedSamples) {
		setError(
			error,
			"Volumetric source sample count does not match dimensions."
		);
		return false;
	}

	std::ofstream output(
		path,
		std::ios::binary |
		std::ios::trunc
	);

	if (!output) {
		setError(
			error,
			"Could not open volume file for writing: " +
			path.string()
		);
		return false;
	}

	const std::size_t byteCount =
		volume.samples.size() *
		sizeof(float);

	output.write(
		reinterpret_cast<const char*>(
			volume.samples.data()
			),
		static_cast<std::streamsize>(
			byteCount
			)
	);

	if (!output.good()) {
		setError(
			error,
			"Volume file write failed: " +
			path.string()
		);
		return false;
	}

	return true;
}

bool readFloat32Volume(
	const fs::path& path,
	VolumetricSourceMetadata& volume,
	std::string* error) {

	if (lowerText(volume.format) != "float32_sdf") {
		setError(
			error,
			"Unsupported volume format: " +
			volume.format
		);
		return false;
	}

	const std::size_t expectedSamples =
		volume.expectedSampleCount();

	if (expectedSamples == 0u) {
		setError(
			error,
			"Volume dimensions are missing or invalid."
		);
		return false;
	}

	const std::size_t expectedBytes =
		expectedSamples *
		sizeof(float);

	std::ifstream input(
		path,
		std::ios::binary |
		std::ios::ate
	);

	if (!input) {
		setError(
			error,
			"Could not open volume file: " +
			path.string()
		);
		return false;
	}

	const std::streamoff fileBytes =
		input.tellg();

	if (fileBytes !=
		static_cast<std::streamoff>(
			expectedBytes
			)) {

		setError(
			error,
			"Volume file byte count does not match "
			"the declared dimensions."
		);
		return false;
	}

	input.seekg(
		0,
		std::ios::beg
	);

	volume.samples.assign(
		expectedSamples,
		0.0f
	);

	input.read(
		reinterpret_cast<char*>(
			volume.samples.data()
			),
		static_cast<std::streamsize>(
			expectedBytes
			)
	);

	if (!input.good()) {
		setError(
			error,
			"Volume file read failed: " +
			path.string()
		);
		volume.samples.clear();
		return false;
	}

	for (float sample : volume.samples) {
		if (!std::isfinite(sample)) {
			setError(
				error,
				"Volume file contains a non-finite sample."
			);
			volume.samples.clear();
			return false;
		}
	}

	return true;
}

const char* alphaName(AlphaMode mode) { return mode == AlphaMode::Mask ? "MASK" : mode == AlphaMode::Blend ? "BLEND" : "OPAQUE"; }

void mergeManifestMetadata(const StaticParticleAsset& manifest, StaticParticleAsset& imported) {
	imported.name = manifest.name;
	imported.id = manifest.id;
	imported.schema = manifest.schema;
	imported.schemaVersion = manifest.schemaVersion;
	imported.assetRevision = manifest.assetRevision;
	imported.anchor = manifest.anchor;
	imported.collision = manifest.collision;
	imported.volumetricSource = manifest.volumetricSource;
	imported.surfaceTargets = manifest.surfaceTargets;
	imported.subLinks = manifest.subLinks;
	SourceProvenance source = imported.source;
	source.manifestFile = manifest.source.manifestFile;
	source.assetRoot = manifest.source.assetRoot;
	source.licenseNote = manifest.source.licenseNote;
	source.sourceUnits = manifest.source.sourceUnits;
	source.sourceUpAxis = manifest.source.sourceUpAxis;
	imported.source = std::move(source);
	for (const TextureResource& texture : manifest.textures) {
		if (!imported.findTexture(texture.id)) imported.textures.push_back(texture);
	}
	// Preserve extended material metadata when a manifest material has the same
	// name as an authored MTL slot. The MTL geometry ranges remain authoritative.
	for (MaterialSlot& material : imported.materials) {
		for (const MaterialSlot& saved : manifest.materials) if (saved.name == material.name) {
			const std::string base = material.baseColorTextureId;
			const std::string alpha = material.alphaTextureId;
			const std::string height = material.heightTextureId;
			material = saved;
			if (!base.empty()) material.baseColorTextureId = base;
			if (!alpha.empty()) material.alphaTextureId = alpha;
			if (!height.empty()) material.heightTextureId = height;
			break;
		}
	}
}

fs::path textureSourcePath(const TextureResource& texture, const fs::path& root) {
	std::error_code error;
	if (!texture.sourcePath.empty() && fs::is_regular_file(fs::path(texture.sourcePath), error)) return fs::path(texture.sourcePath);
	const fs::path relative = root / fs::path(texture.relativePath);
	if (fs::is_regular_file(relative, error)) return relative;
	return {};
}

// Each attachment has its own namespace for geometry, material slots and
// texture names. It is a render resource, not another catalogued static particle.
bool writeAttachmentBundle(SubLinkDefinition& link, const fs::path& temporary,
	StaticAssetOperationReport& report) {
	if (!link.attachment) return link.attachmentManifest.empty();
	StaticParticleAsset child = *link.attachment;
	const fs::path relative = fs::path("attachments") / subLinkSlotName(link.slotIndex);
	const fs::path folder = temporary / relative;
	std::error_code ec;
	for (const char* dir : { "geometry", "materials", "textures" }) {
		fs::create_directories(folder / dir, ec);
		if (ec) { report.errors.push_back("Cannot create attachment directory: " + folder.string()); return false; }
	}
	child.id = INVALID_ASSET_ID;
	child.schemaVersion = 1;
	child.subLinks.clear();
	child.volumetricSource = {};
	child.source.geometryFile = "geometry/mesh.obj";
	child.source.materialFile = "materials/mesh.mtl";
	// Keep material names unambiguous in OBJ/MTL (the importer also creates a default slot).
	std::set<std::string> names{ "Default Material" };
	for (std::size_t i = 0; i < child.materials.size(); ++i) {
		auto& name = child.materials[i].name;
		if (name.empty() || !names.insert(name).second) {
			const std::string original = name.empty() ? "Material" : name;
			name = "Slot_" + std::to_string(i) + "_" + sanitizeAssetName(original);
			while (!names.insert(name).second) name += "_";
		}
	}
	std::string writeError;
	for (std::size_t i = 0; i < child.textures.size(); ++i) {
		auto& texture = child.textures[i];
		const fs::path source = textureSourcePath(texture, fs::path(child.source.assetRoot));
		const fs::path target = folder / "textures" / ("texture_" + std::to_string(i) + ".png");
		const bool hasPixels = texture.type == TextureType::Texture2D && texture.loaded &&
			ImageRGBA8{ texture.width, texture.height, texture.pixels }.valid();
		if (hasPixels) {
			// CPU pixels have already been flipped for GL; flip back for a portable PNG.
			ImageRGBA8 image{ texture.width, texture.height, texture.pixels };
			const std::size_t stride = static_cast<std::size_t>(image.width) * 4u;
			for (std::uint32_t y = 0; y < image.height / 2u; ++y) {
				auto a = image.pixels.begin() + y * stride;
				auto b = image.pixels.begin() + (image.height - 1u - y) * stride;
				std::swap_ranges(a, a + stride, b);
			}
			if (!writePngImage(target, image, &writeError)) { report.errors.push_back(writeError); return false; }
		}
		else if (!source.empty() && lowerText(source.extension().string()) == ".png") {
			fs::copy_file(source, target, fs::copy_options::overwrite_existing, ec);
			if (ec) { report.errors.push_back("Attachment texture copy failed: " + source.string()); return false; }
		}
		else {
			report.warnings.push_back(subLinkSlotName(link.slotIndex) + ": missing/unsupported texture replaced by white: " + texture.relativePath);
			if (!writePngImage(target, makeSolidImage(4u, 4u, 255u, 255u, 255u), &writeError)) {
				report.errors.push_back(writeError); return false;
			}
		}
		texture.relativePath = (fs::path("textures") / target.filename()).generic_string();
		report.filesWritten.push_back(target);
	}
	child.source.assetRoot = folder.string();
	child.source.manifestFile = "attachment.vspa-part.json";
	if (!writeStaticParticleObj(child, folder / child.source.geometryFile, "../materials/mesh.mtl", &writeError) ||
		!writeStaticParticleMtl(child, folder / child.source.materialFile, &writeError)) {
		report.errors.push_back(writeError); return false;
	}
	report.filesWritten.push_back(folder / child.source.geometryFile);
	report.filesWritten.push_back(folder / child.source.materialFile);
	const fs::path manifest = folder / child.source.manifestFile;
	VspaSaveReport childReport;
	if (!writeVspaManifest(manifest, child, childReport)) {
		report.errors.insert(report.errors.end(), childReport.errors.begin(), childReport.errors.end());
		return false;
	}
	report.filesWritten.push_back(manifest);
	link.attachmentManifest = (relative / child.source.manifestFile).generic_string();
	return true;
}

} // namespace

bool writeStaticParticleObj(const StaticParticleAsset& asset, const fs::path& objPath,
	const std::string& materialReference, std::string* error) {
	if (asset.mesh.empty() || asset.mesh.normals.size() != asset.mesh.positions.size()) {
		setError(error, "OBJ writer requires a non-empty indexed mesh with one normal per vertex."); return false;
	}
	const bool hasUvs = asset.mesh.uvs.size() == asset.mesh.positions.size();
	std::ofstream output(objPath, std::ios::trunc); if (!output) { setError(error, "Could not open OBJ for writing: " + objPath.string()); return false; }
	output << "# VitruGen Static Particle Asset indexed OBJ\n";
	output << "# vertices " << asset.mesh.positions.size() << " triangles " << asset.mesh.triangleCount() << "\n";
	if (!materialReference.empty()) output << "mtllib " << forward(fs::path(materialReference)) << "\n";
	output << "o SP_MCAD_MESH\n" << std::fixed << std::setprecision(7);
	for (const Vec3& p : asset.mesh.positions) output << "v " << p.x << ' ' << p.y << ' ' << p.z << '\n';
	if (hasUvs) for (const Vec2& uv : asset.mesh.uvs) output << "vt " << uv.x << ' ' << uv.y << '\n';
	for (const Vec3& normal : asset.mesh.normals) output << "vn " << normal.x << ' ' << normal.y << ' ' << normal.z << '\n';
	auto face = [&](std::size_t offset) {
		const std::uint32_t a = asset.mesh.indices[offset] + 1u, b = asset.mesh.indices[offset + 1u] + 1u, c = asset.mesh.indices[offset + 2u] + 1u;
		if (hasUvs) output << "f " << a << '/' << a << '/' << a << ' ' << b << '/' << b << '/' << b << ' ' << c << '/' << c << '/' << c << '\n';
		else output << "f " << a << "//" << a << ' ' << b << "//" << b << ' ' << c << "//" << c << '\n';
	};
	if (asset.submeshes.empty()) {
		if (!asset.materials.empty()) output << "usemtl " << asset.materials.front().name << '\n';
		for (std::size_t i = 0; i + 2u < asset.mesh.indices.size(); i += 3u) face(i);
	}
	else {
		for (const SubMesh& submesh : asset.submeshes) {
			output << "g " << (submesh.name.empty() ? "Mesh" : submesh.name) << '\n';
			if (submesh.materialIndex < asset.materials.size()) output << "usemtl " << asset.materials[submesh.materialIndex].name << '\n';
			const std::size_t end = (std::min)(asset.mesh.indices.size(), static_cast<std::size_t>(submesh.firstIndex) + submesh.indexCount);
			for (std::size_t i = submesh.firstIndex; i + 2u < end; i += 3u) face(i);
		}
	}
	if (!output.good()) { setError(error, "OBJ write failed: " + objPath.string()); return false; }
	return true;
}

bool writeStaticParticleMtl(const StaticParticleAsset& asset, const fs::path& mtlPath, std::string* error) {
	std::ofstream output(mtlPath, std::ios::trunc); if (!output) { setError(error, "Could not open MTL for writing: " + mtlPath.string()); return false; }
	output << "# VitruGen Static Particle Asset materials\n" << std::fixed << std::setprecision(6);
	for (const MaterialSlot& material : asset.materials) {
		output << "\nnewmtl " << material.name << '\n';
		output << "Ka " << material.ambientFactor[0] << ' ' << material.ambientFactor[1] << ' ' << material.ambientFactor[2] << '\n';
		output << "Kd " << material.baseColorFactor[0] << ' ' << material.baseColorFactor[1] << ' ' << material.baseColorFactor[2] << '\n';
		output << "Ks " << material.specularFactor[0] << ' ' << material.specularFactor[1] << ' ' << material.specularFactor[2] << '\n';
		output << "Ke " << material.emissiveFactor[0] << ' ' << material.emissiveFactor[1] << ' ' << material.emissiveFactor[2] << '\n';
		output << "Ns " << material.shininess << "\nNi " << material.opticalDensity << "\nd " << material.baseColorFactor[3] << "\nillum " << material.legacyIlluminationModel << '\n';
		auto map = [&](const char* tag, const std::string& id) { const TextureResource* texture = asset.findTexture(id); if (texture) output << tag << " ../textures/" << fs::path(texture->relativePath).filename().generic_string() << '\n'; };
		map("map_Kd", material.baseColorTextureId); map("map_d", material.alphaTextureId); map("map_bump", material.heightTextureId); map("map_Ke", material.emissiveTextureId);
		output << "# alpha_mode " << alphaName(material.alphaMode) << " cutoff " << material.alphaCutoff << '\n';
	}
	if (!output.good()) { setError(error, "MTL write failed: " + mtlPath.string()); return false; }
	return true;
}

bool exportStaticParticleAssemblyObj(const StaticParticleAsset& asset,
	const std::array<SubLinkPreviewPose, kSubLinkSlotCount>& poses, bool fillBase,
	const fs::path& exportRoot, StaticAssetOperationReport& report) {
	report = {};
	report.phase = "validating assembly OBJ";
	if (!asset.validate(&report.errors) || !asset.validateSubLinks(&report.errors) ||
		!std::isfinite(asset.collision.radius) || asset.collision.radius <= 0) return false;

	StaticParticleAsset combined;
	combined.name = asset.name + "_assembly";
	combined.collision = asset.collision;
	const auto append = [&](const StaticParticleAsset& part, const std::string& prefix,
		const SubLinkPreviewTransform& transform, float authoredScale, bool fill) {
		// GPU upload computes bounds from expanded, indexed vertices. Match that
		// convention even for imported meshes containing unused vertices.
		if (part.mesh.empty()) return false;
		Vec3 lo = part.mesh.positions[part.mesh.indices.front()];
		Vec3 hi = lo;
		for (auto index : part.mesh.indices) {
			const auto& p = part.mesh.positions[index];
			lo.x = (std::min)(lo.x, p.x); lo.y = (std::min)(lo.y, p.y); lo.z = (std::min)(lo.z, p.z);
			hi.x = (std::max)(hi.x, p.x); hi.y = (std::max)(hi.y, p.y); hi.z = (std::max)(hi.z, p.z);
		}
		const Vec3 center{ 0.5f * (lo.x + hi.x), 0.5f * (lo.y + hi.y), 0.5f * (lo.z + hi.z) };
		const float extent = (std::max)(hi.x - lo.x, (std::max)(hi.y - lo.y, hi.z - lo.z));
		if (!std::isfinite(extent) || extent <= 0 ||
			part.mesh.normals.size() != part.mesh.positions.size() ||
			combined.mesh.positions.size() + part.mesh.positions.size() >= (std::numeric_limits<std::uint32_t>::max)() ||
			combined.mesh.indices.size() + part.mesh.indices.size() >= (std::numeric_limits<std::uint32_t>::max)()) return false;
		const float fit = 2.0f * asset.collision.radius / extent;
		const float scale = (fill ? fit : (std::min)(1.0f, fit)) * authoredScale;
		const auto vertexFirst = static_cast<std::uint32_t>(combined.mesh.positions.size());
		const auto indexFirst = static_cast<std::uint32_t>(combined.mesh.indices.size());
		const auto materialFirst = static_cast<std::uint32_t>(combined.materials.size());
		for (std::size_t i = 0; i < part.mesh.positions.size(); ++i) {
			const auto& p = part.mesh.positions[i];
			const auto r = rotateSubLinkPreviewVector(transform, { (p.x - center.x) * scale,
				(p.y - center.y) * scale, (p.z - center.z) * scale });
			combined.mesh.positions.push_back({ r.x + transform.centerOffset.x,
				r.y + transform.centerOffset.y, r.z + transform.centerOffset.z });
			combined.mesh.normals.push_back(rotateSubLinkPreviewVector(transform, part.mesh.normals[i]));
			// Missing UVs on untextured components must not erase the other components' UVs.
			combined.mesh.uvs.push_back(part.mesh.uvs.size() == part.mesh.positions.size() ? part.mesh.uvs[i] : Vec2{});
		}
		for (auto index : part.mesh.indices) combined.mesh.indices.push_back(vertexFirst + index);

		std::unordered_map<std::string, std::string> textureIds;
		for (std::size_t i = 0; i < part.textures.size(); ++i) {
			auto texture = part.textures[i];
			const auto newId = prefix + "_TEX_" + std::to_string(i);
			textureIds.emplace(texture.id, newId);
			const auto source = textureSourcePath(texture, fs::path(part.source.assetRoot));
			texture.sourcePath = source.string();
			texture.id = newId;
			texture.relativePath = "textures/" + newId + ".png";
			combined.textures.push_back(std::move(texture));
		}
		const auto remap = [&](std::string& id) {
			if (id.empty()) return;
			const auto found = textureIds.find(id);
			id = found == textureIds.end() ? "" : found->second;
		};
		for (std::size_t i = 0; i < part.materials.size(); ++i) {
			auto material = part.materials[i];
			material.name = prefix + "_MAT_" + std::to_string(i);
			remap(material.baseColorTextureId); remap(material.alphaTextureId);
			remap(material.heightTextureId); remap(material.normalTextureId);
			remap(material.emissiveTextureId); remap(material.metallicRoughnessTextureId);
			remap(material.occlusionTextureId);
			for (auto& id : material.customTextureIds) remap(id);
			combined.materials.push_back(std::move(material));
		}
		if (part.materials.empty()) {
			combined.materials.emplace_back();
			combined.materials.back().name = prefix + "_MAT_0";
		}
		// Preserve every triangle once, including meshes with uncovered ranges.
		// The OBJ's groups have stable component prefixes and per-range material bindings.
		std::vector<int> ranges(part.mesh.triangleCount(), -1);
		for (std::size_t r = 0; r < part.submeshes.size(); ++r) {
			const auto& sub = part.submeshes[r];
			if (sub.firstIndex % 3u != 0u) return false;
			for (std::size_t t = sub.firstIndex / 3u; t < (sub.firstIndex + sub.indexCount) / 3u; ++t)
				ranges[t] = static_cast<int>(r);
		}
		for (std::size_t begin = 0; begin < ranges.size();) {
			std::size_t end = begin + 1;
			while (end < ranges.size() && ranges[end] == ranges[begin]) ++end;
			const int range = ranges[begin];
			const auto material = range < 0 ? 0u : part.submeshes[range].materialIndex;
			combined.submeshes.push_back({ prefix + (range < 0 ? "" : "_PART_" + std::to_string(range)),
				indexFirst + static_cast<std::uint32_t>(begin * 3u),
				static_cast<std::uint32_t>((end - begin) * 3u), materialFirst + material });
			begin = end;
		}
		return true;
	};
	if (!append(asset, "BASE", {}, 1.0f, fillBase)) {
		report.errors.push_back("Base mesh cannot be exported."); return false;
	}
	for (const auto& link : asset.subLinks) {
		if (!link.attachment) continue;
		if (!append(*link.attachment, subLinkSlotName(link.slotIndex),
			evaluateSubLinkPreview(link, poses[link.slotIndex]), link.meshScale, false)) {
			report.errors.push_back("Attachment mesh cannot be exported: " + subLinkSlotName(link.slotIndex)); return false;
		}
	}
	combined.refreshDerivedData();
	if (!combined.validate(&report.errors)) return false;

	report.phase = "creating assembly OBJ folder";
	std::error_code ec;
	fs::create_directories(exportRoot, ec);
	if (ec) { report.errors.push_back(ec.message()); return false; }
	const std::string base = sanitizeAssetName(combined.name);
	// Never overwrite an earlier export, nor the editable root bundle or p0.obj.
	fs::path destination;
	for (int i = 0; i < 10000; ++i) {
		destination = exportRoot / (base + (i == 0 ? "" : "_" + std::to_string(i)));
		if (fs::create_directory(destination, ec)) break;
		if (ec || i == 9999) { report.errors.push_back("Cannot create unique export folder: " + destination.string()); return false; }
	}
	report.assetRoot = destination;
	for (const char* dir : { "geometry", "materials", "textures" }) {
		fs::create_directories(destination / dir, ec);
		if (ec) { report.errors.push_back(ec.message()); return false; }
	}
	report.phase = "writing assembly OBJ/MTL and textures";
	std::string error;
	const auto obj = destination / "geometry" / (base + ".obj");
	const auto mtl = destination / "materials" / (base + ".mtl");
	// Write texture payloads first; prefer current CPU pixels (GL row order).
	for (const auto& texture : combined.textures) {
		const fs::path target = destination / texture.relativePath;
		ImageRGBA8 image{ texture.width, texture.height, texture.pixels };
		bool written = false;
		if (texture.type == TextureType::Texture2D && texture.loaded && image.valid()) {
			const std::size_t stride = static_cast<std::size_t>(image.width) * 4u;
			for (std::uint32_t y = 0; y < image.height / 2u; ++y) {
				auto a = image.pixels.begin() + y * stride;
				auto b = image.pixels.begin() + (image.height - 1u - y) * stride;
				std::swap_ranges(a, a + stride, b);
			}
			written = writePngImage(target, image, &error);
		}
		else if (!texture.sourcePath.empty() && lowerText(fs::path(texture.sourcePath).extension().string()) == ".png") {
			fs::copy_file(texture.sourcePath, target, fs::copy_options::none, ec);
			written = !ec; if (ec) error = ec.message();
		}
		else {
			report.warnings.push_back("Missing/unsupported texture replaced with white: " + texture.id);
			written = writePngImage(target, makeSolidImage(4, 4, 255, 255, 255), &error);
		}
		if (!written) { report.errors.push_back(error); return false; }
	}
	if (!writeStaticParticleMtl(combined, mtl, &error) ||
		!writeStaticParticleObj(combined, obj, "../materials/" + base + ".mtl", &error)) {
		report.errors.push_back(error); return false;
	}
	report.filesWritten.push_back(obj);
	report.filesWritten.push_back(mtl);
	for (const auto& texture : combined.textures) report.filesWritten.push_back(destination / texture.relativePath);
	report.phase = "assembly OBJ exported";
	report.success = true;
	return true;
}

static bool readStaticParticleSourceImpl(const fs::path& manifestPath, StaticParticleAsset& output,
	StaticAssetOperationReport& report, bool attachmentOnly) {
	report = StaticAssetOperationReport{}; report.phase = "reading VSPA"; report.manifestPath = manifestPath; report.assetRoot = manifestPath.parent_path();
	StaticParticleAsset manifestAsset; VspaLoadReport manifestReport;
	if (!loadVspaManifest(manifestPath, manifestAsset, manifestReport)) { report.errors = manifestReport.errors; report.warnings = manifestReport.warnings; return false; }
	if (attachmentOnly) {
		if (manifestAsset.schemaVersion != 1u || !manifestAsset.subLinks.empty() || manifestAsset.volumetricSource.available ||
			manifestAsset.source.geometryFile != "geometry/mesh.obj" || manifestAsset.source.materialFile != "materials/mesh.mtl") {
			report.errors.push_back("Attachment must contain canonical plain render geometry, not another assembly or native volume.");
			return false;
		}
		// No external attachment geometry/texture paths or fuzzy fallback.
		std::error_code ec;
		const auto canonicalRoot = fs::weakly_canonical(report.assetRoot, ec);
		const auto exactFile = [&](const fs::path& relative) {
			if (relative.empty() || relative.has_root_path() || !fs::is_regular_file(report.assetRoot / relative, ec) || ec) return false;
			const auto resolved = fs::weakly_canonical(report.assetRoot / relative, ec);
			return !ec && resolved.lexically_relative(canonicalRoot) == relative;
		};
		if (ec || !exactFile("geometry/mesh.obj") || !exactFile("materials/mesh.mtl")) {
			report.errors.push_back("Required attachment geometry or material is missing/unsafe.");
			return false;
		}
		for (const auto& texture : manifestAsset.textures) {
			const fs::path relative(texture.relativePath);
			if (relative.parent_path() != fs::path("textures") || !exactFile(relative)) {
				report.errors.push_back("Attachment texture is missing/unsafe: " + texture.relativePath);
				return false;
			}
		}
	}
	report.warnings.insert(report.warnings.end(), manifestReport.warnings.begin(), manifestReport.warnings.end());
	fs::path objPath = report.assetRoot / fs::path(manifestAsset.source.geometryFile);
	std::error_code error;
	if (!fs::is_regular_file(objPath, error)) {
		for (const fs::path& file : manifestReport.filesFound) if (file.extension() == ".obj" || file.extension() == ".OBJ") { objPath = file; break; }
	}
	report.phase = "loading OBJ/MTL"; StaticParticleAsset imported; ObjImportReport importReport;
	if (!importObjStaticParticle(objPath, report.assetRoot, imported, importReport)) { report.errors = importReport.errors; report.warnings.insert(report.warnings.end(), importReport.warnings.begin(), importReport.warnings.end()); return false; }
	report.warnings.insert(
		report.warnings.end(),
		importReport.warnings.begin(),
		importReport.warnings.end()
	);

	mergeManifestMetadata(
		manifestAsset,
		imported
	);
	if (attachmentOnly) {
		// The private manifest is authoritative for material and texture IDs.
		// OBJ/MTL import supplies geometry ranges; map them back by material name.
		for (auto& range : imported.submeshes) {
			if (range.materialIndex >= imported.materials.size()) return false;
			const auto& name = imported.materials[range.materialIndex].name;
			const auto it = std::find_if(manifestAsset.materials.begin(), manifestAsset.materials.end(),
				[&](const MaterialSlot& slot) { return slot.name == name; });
			if (it == manifestAsset.materials.end()) {
				report.errors.push_back("Attachment mesh references an unknown manifest material: " + name);
				return false;
			}
			range.materialIndex = static_cast<std::uint32_t>(it - manifestAsset.materials.begin());
		}
		imported.materials = manifestAsset.materials;
		imported.textures = manifestAsset.textures;
		// Preserve original range names rather than adding the OBJ object prefix on every save.
		if (manifestAsset.submeshes.size() == imported.submeshes.size()) {
			for (std::size_t i = 0; i < imported.submeshes.size(); ++i)
				if (manifestAsset.submeshes[i].indexCount == imported.submeshes[i].indexCount &&
					manifestAsset.submeshes[i].materialIndex == imported.submeshes[i].materialIndex)
					imported.submeshes[i].name = manifestAsset.submeshes[i].name;
		}
	}
	else {
		for (auto& link : imported.subLinks) {
			if (link.attachmentManifest.empty()) continue; // meshless joint
			report.phase = "loading " + subLinkSlotName(link.slotIndex);
			StaticParticleAsset child;
			StaticAssetOperationReport childReport;
			if (!readStaticParticleSourceImpl(report.assetRoot / link.attachmentManifest, child, childReport, true)) {
				for (const auto& error : childReport.errors)
					report.errors.push_back(subLinkSlotName(link.slotIndex) + ": " + error);
				report.errors.push_back("Could not load attachment " + link.attachmentManifest);
				return false;
			}
			report.warnings.insert(report.warnings.end(), childReport.warnings.begin(), childReport.warnings.end());
			link.attachment = std::make_shared<const StaticParticleAsset>(std::move(child));
		}
	}

	// ---------------------------------------------------------
	// Load the optional native SP_MCAD scalar field.
	//
	// This is CPU-only bundle I/O. Upload to CUDA occurs later,
	// on the EuclidEngine render/main thread.
	// ---------------------------------------------------------
	if (imported.volumetricSource.available) {

		report.phase =
			"loading volumetric source";

		const fs::path volumePath =
			report.assetRoot /
			fs::path(
				imported.volumetricSource.file
			);

		std::string volumeError;

		if (!readFloat32Volume(
			volumePath,
			imported.volumetricSource,
			&volumeError)) {

			report.errors.push_back(
				volumeError
			);

			return false;
		}

		report.filesWritten.push_back(
			volumePath
		);
	}

	// Preserve unassigned local compatibility resources as forward-compatible
	// metadata. This keeps alpha/camo/control masks and cubemap faces in VSPA
	// without pretending the A0 renderer supports those roles.
	if (!attachmentOnly) {
		std::set<std::string> represented;
		for (const TextureResource& texture : imported.textures) {
			if (!texture.sourcePath.empty()) represented.insert(lowerText(fs::path(texture.sourcePath).filename().string()));
			else represented.insert(lowerText(fs::path(texture.relativePath).filename().string()));
		}
		const fs::path texturesRoot = report.assetRoot / "textures";
		if (fs::is_directory(texturesRoot, error)) {
			for (const fs::directory_entry& entry : fs::recursive_directory_iterator(texturesRoot, error)) {
				if (error || !entry.is_regular_file(error)) continue;
				const std::string extension = lowerText(entry.path().extension().string());
				if (extension != ".png") continue;
				const std::string filename = lowerText(entry.path().filename().string());
				if (!represented.insert(filename).second) continue;
				TextureResource resource;
				resource.id = "extra_" + sanitizeAssetName(entry.path().stem().string());
				resource.relativePath = portableRelativePath(entry.path(), report.assetRoot);
				resource.sourcePath = entry.path().string();
				resource.valid = true;
				const std::string parent = lowerText(entry.path().parent_path().filename().string());
				if (parent.find("cubemap") != std::string::npos) {
					resource.type = TextureType::Cubemap;
					resource.usage = TextureUsage::LegacyReflection;
				}
				else if (filename.find("bump") != std::string::npos) resource.usage = TextureUsage::Height;
				else if (filename.find("alpha") != std::string::npos) resource.usage = TextureUsage::AlphaMask;
				else resource.usage = TextureUsage::Custom;
				resource.colorSpace = TextureColorSpace::Linear;
				resource.renderingDeferred = true;
				imported.textures.push_back(std::move(resource));
			}
		}
	}
	report.phase = "resolving textures";
	for (TextureResource& texture : imported.textures) {
		if (texture.type != TextureType::Texture2D) { texture.renderingDeferred = true; continue; }
		const fs::path sourcePath = textureSourcePath(texture, report.assetRoot);
		if (sourcePath.empty()) { texture.loaded = false; texture.valid = false; report.warnings.push_back("Texture fallback active; file missing: " + texture.relativePath); continue; }
		ImageRGBA8 image; std::string imageError;
		if (!loadPngImage(sourcePath, image, &imageError, true)) { texture.loaded = false; texture.valid = false; report.warnings.push_back("Texture fallback active: " + imageError); continue; }
		texture.width = image.width; texture.height = image.height; texture.channels = 4u; texture.pixels = std::move(image.pixels); texture.loaded = true; texture.valid = true; texture.sourcePath = sourcePath.string();
	}
	imported.refreshDerivedData(); std::vector<std::string> validation;
	if (!imported.validate(&validation)) { report.errors.insert(report.errors.end(), validation.begin(), validation.end()); return false; }
	output = std::move(imported);
	report.phase = "complete";
	report.success = true;
	return true;
}

bool readStaticParticleSource(const fs::path& manifestPath, StaticParticleAsset& output,
	StaticAssetOperationReport& report) {
	return readStaticParticleSourceImpl(manifestPath, output, report, false);
}

bool loadStaticParticleBundle(const fs::path& manifestPath, StaticParticleAsset& output,
	StaticAssetOperationReport& report, ProjectAssetRepository* repository, const fs::path& workspaceObj) {
	StaticParticleAsset imported;
	if (!readStaticParticleSource(manifestPath, imported, report)) return false;
	report.success = false;
	std::error_code error;
	if (repository) { AssetId id = repository->addStaticParticle(imported); repository->setActiveStaticParticle(id); imported.id = id; }
	if (!workspaceObj.empty()) {
		report.phase = "refreshing p0"; fs::create_directories(workspaceObj.parent_path(), error);
		const fs::path workspaceMtl = workspaceObj.parent_path() / (workspaceObj.stem().string() + ".mtl"); std::string writeError;
		if (!writeStaticParticleMtl(imported, workspaceMtl, &writeError) || !writeStaticParticleObj(imported, workspaceObj, workspaceMtl.filename().generic_string(), &writeError)) { report.errors.push_back("p0.obj refresh failed: " + writeError); return false; }
		report.filesWritten.push_back(workspaceObj); report.filesWritten.push_back(workspaceMtl);
	}
	output = std::move(imported); report.phase = "complete"; report.success = true; return true;
}

bool saveStaticParticleBundle(const StaticParticleAsset& source, const fs::path& outputRoot,
	const std::string& displayName, const fs::path& workspaceObj, StaticAssetOperationReport& report) {
	report = StaticAssetOperationReport{}; report.phase = "validating mesh";
	StaticParticleAsset asset = source; asset.name = displayName.empty() ? source.name : displayName;
	if (!asset.subLinks.empty()) asset.schemaVersion = kStaticParticleSchemaVersion;
	if (asset.schemaVersion < 1u || asset.schemaVersion > kStaticParticleSchemaVersion ||
		!asset.validateSubLinks(&report.errors)) {
		if (report.errors.empty()) report.errors.push_back("Unsupported VSPA save schema version.");
		return false;
	}
	const std::string safeName = sanitizeAssetName(asset.name);
	const fs::path staticRoot = outputRoot / "STATIC_PARTICLES";
	const fs::path destination = staticRoot / safeName;
	const fs::path temporary = staticRoot / (safeName + ".__saving__");
	const fs::path backup = staticRoot / (safeName + ".__previous__");
	report.assetRoot = destination; report.manifestPath = destination / (safeName + ".vspa.json");
	std::error_code error; fs::create_directories(staticRoot, error);
	if (error || !safeGeneratedPath(temporary, staticRoot)) { report.errors.push_back("Output path is unsafe or unavailable."); return false; }
	fs::remove_all(
		temporary,
		error
	);

	error.clear();

	fs::create_directories(
		temporary / "geometry",
		error
	);

	fs::create_directories(
		temporary / "materials",
		error
	);

	fs::create_directories(
		temporary / "textures",
		error
	);

	fs::create_directories(
		temporary / "volume",
		error
	);

	fs::create_directories(
		temporary / "preview",
		error
	);

	fs::create_directories(
		temporary / "reports",
		error
	);
	if (error) { report.errors.push_back("Temporary bundle directory could not be created."); return false; }
	if (asset.mesh.uvs.size() != asset.mesh.positions.size()) { report.phase = "generating UVs"; const MeshUVGenerationReport uv = generateBoxAtlasUVs(asset.mesh); if (!uv.success) { report.errors.insert(report.errors.end(), uv.errors.begin(), uv.errors.end()); fs::remove_all(temporary, error); return false; } }
	asset.refreshDerivedData();
	if (asset.materials.empty()) asset.materials.emplace_back();
	bool hasBaseColor = false; for (const MaterialSlot& material : asset.materials) if (!material.baseColorTextureId.empty() && asset.findTexture(material.baseColorTextureId)) hasBaseColor = true;
	if (!hasBaseColor) {
		TextureResource texture; texture.id = "tex_" + safeName + "_basecolor"; texture.relativePath = "textures/" + safeName + "_basecolor.png"; texture.usage = TextureUsage::BaseColor; texture.colorSpace = TextureColorSpace::SRGB; texture.width = 1024u; texture.height = 1024u; texture.channels = 4u; texture.pixels = makeSolidImage(1024u, 1024u, 190u, 195u, 200u).pixels; texture.loaded = true; texture.valid = true; asset.textures.push_back(std::move(texture)); asset.materials.front().baseColorTextureId = asset.textures.back().id;
	}
	const std::string guideId = "tex_" + safeName + "_uv_guide";
	if (!asset.findTexture(guideId)) { TextureResource guide; guide.id = guideId; guide.relativePath = "textures/" + safeName + "_uv_guide.png"; guide.usage = TextureUsage::Custom; guide.colorSpace = TextureColorSpace::SRGB; guide.renderingDeferred = true; asset.textures.push_back(std::move(guide)); }
	asset.source.geometryFile =
		"geometry/" +
		safeName +
		".obj";

	asset.source.materialFile =
		"materials/" +
		safeName +
		".mtl";

	asset.source.assetRoot =
		destination.string();

	asset.source.manifestFile =
		safeName +
		".vspa.json";

	// ---------------------------------------------------------
	// Normalize native volume output.
	// ---------------------------------------------------------
	if (asset.volumetricSource.available) {

		asset.volumetricSource.file =
			"volume/base_volume.f32";

		asset.volumetricSource.format =
			"FLOAT32_SDF";

		const std::size_t expectedSamples =
			asset.volumetricSource.expectedSampleCount();

		if (expectedSamples == 0u) {

			report.errors.push_back(
				"Native volume dimensions are invalid."
			);

			fs::remove_all(
				temporary,
				error
			);

			return false;
		}

		if (asset.volumetricSource.samples.size() !=
			expectedSamples) {

			report.errors.push_back(
				"Native volume sample count does not match dimensions."
			);

			fs::remove_all(
				temporary,
				error
			);

			return false;
		}
	}
	std::vector<std::string> validation; if (!asset.validate(&validation)) { report.errors.insert(report.errors.end(), validation.begin(), validation.end()); fs::remove_all(temporary, error); return false; }
	const fs::path obj = temporary / asset.source.geometryFile; const fs::path mtl = temporary / asset.source.materialFile; std::string writeError;
	report.phase = "writing OBJ"; if (!writeStaticParticleObj(asset, obj, "../materials/" + safeName + ".mtl", &writeError)) { report.errors.push_back(writeError); fs::remove_all(temporary, error); return false; } report.filesWritten.push_back(obj);
	report.phase = "writing MTL"; if (!writeStaticParticleMtl(asset, mtl, &writeError)) { report.errors.push_back(writeError); fs::remove_all(temporary, error); return false; } report.filesWritten.push_back(mtl);
	report.phase = "writing/copying textures";
	for (TextureResource& texture : asset.textures) {
		const fs::path destinationTexture = temporary / "textures" / fs::path(texture.relativePath).filename(); texture.relativePath = "textures/" + destinationTexture.filename().generic_string();
		if (texture.id == guideId) continue;
		const fs::path sourceTexture = textureSourcePath(texture, fs::path(source.source.assetRoot));
		if (!sourceTexture.empty()) {
			// Preserve imported PNG bytes and their authored row orientation.
			fs::copy_file(sourceTexture, destinationTexture, fs::copy_options::overwrite_existing, error);
			if (error) { report.errors.push_back("Texture copy failed: " + sourceTexture.string()); fs::remove_all(temporary, error); return false; }
		}
		else if (texture.width > 0u && texture.height > 0u && texture.pixels.size() == static_cast<std::size_t>(texture.width) * texture.height * 4u) {
			ImageRGBA8 image{ texture.width, texture.height, texture.pixels };
			if (!writePngImage(destinationTexture, image, &writeError)) { report.errors.push_back(writeError); fs::remove_all(temporary, error); return false; }
		}
		else {
			report.warnings.push_back("Missing texture replaced by white fallback: " + texture.relativePath);
			ImageRGBA8 fallback = makeSolidImage(4u, 4u, 255u, 255u, 255u);
			if (!writePngImage(destinationTexture, fallback, &writeError)) { report.errors.push_back(writeError); fs::remove_all(temporary, error); return false; }
		}
		report.filesWritten.push_back(destinationTexture);
	}

	const fs::path guidePath =
		temporary /
		"textures" /
		(safeName + "_uv_guide.png");

	if (!writeUvGuidePng(
		asset.mesh,
		guidePath,
		1024u,
		&writeError)) {

		report.errors.push_back(
			writeError
		);

		fs::remove_all(
			temporary,
			error
		);

		return false;
	}

	report.filesWritten.push_back(
		guidePath
	);

	// ---------------------------------------------------------
	// Write the native scalar field before the manifest.
	//
	// Temporary-bundle validation will immediately read this file
	// back and verify its dimensions and byte count.
	// ---------------------------------------------------------
	if (asset.volumetricSource.available) {

		report.phase =
			"writing native volume";

		const fs::path volumePath =
			temporary /
			fs::path(
				asset.volumetricSource.file
			);

		if (!writeFloat32Volume(
			volumePath,
			asset.volumetricSource,
			&writeError)) {

			report.errors.push_back(
				writeError
			);

			fs::remove_all(
				temporary,
				error
			);

			return false;
		}

		report.filesWritten.push_back(
			volumePath
		);
	}

	// Attachments are saved inside the parent's temporary bundle and validated
	// on reopen before the entire parent directory is atomically replaced.
	report.phase = "writing sub-link attachment bundles";
	for (auto& link : asset.subLinks) {
		if (!writeAttachmentBundle(link, temporary, report)) {
			if (report.errors.empty()) report.errors.push_back("Could not write " + subLinkSlotName(link.slotIndex));
			fs::remove_all(temporary, error);
			return false;
		}
	}

	report.phase =
		"writing VSPA";
	
	VspaSaveReport manifestReport; const fs::path tempManifest = temporary / (safeName + ".vspa.json"); if (!writeVspaManifest(tempManifest, asset, manifestReport)) { report.errors = manifestReport.errors; fs::remove_all(temporary, error); return false; } report.filesWritten.push_back(tempManifest);
	const fs::path saveReport = temporary / "reports" / "save_report.txt"; if (!writeReport(saveReport, asset, report.warnings)) { report.errors.push_back("Save report could not be written."); fs::remove_all(temporary, error); return false; } report.filesWritten.push_back(saveReport);
	report.phase = "validating bundle"; StaticParticleAsset validated; StaticAssetOperationReport validationReport; if (!loadStaticParticleBundle(tempManifest, validated, validationReport, nullptr, {})) { report.errors.push_back("Temporary bundle validation failed."); report.errors.insert(report.errors.end(), validationReport.errors.begin(), validationReport.errors.end()); fs::remove_all(temporary, error); return false; }
	if (!workspaceObj.empty()) { fs::create_directories(workspaceObj.parent_path(), error); const fs::path workspaceMtl = workspaceObj.parent_path() / (workspaceObj.stem().string() + ".mtl"); if (!writeStaticParticleMtl(validated, workspaceMtl, &writeError) || !writeStaticParticleObj(validated, workspaceObj, workspaceMtl.filename().generic_string(), &writeError)) { report.errors.push_back("p0.obj refresh failed: " + writeError); fs::remove_all(temporary, error); return false; } report.filesWritten.push_back(workspaceObj); }
	report.phase = "atomic replace"; fs::remove_all(backup, error); error.clear(); const bool hadDestination = fs::exists(destination, error);
	if (hadDestination) { fs::rename(destination, backup, error); if (error) { report.errors.push_back("Existing asset could not be moved for atomic replacement."); fs::remove_all(temporary, error); return false; } }
	fs::rename(temporary, destination, error);
	if (error) { if (hadDestination) { std::error_code restore; fs::rename(backup, destination, restore); } report.errors.push_back("Atomic asset replacement failed; previous bundle was restored."); return false; }
	fs::remove_all(backup, error); report.assetRoot = destination; report.manifestPath = destination / (safeName + ".vspa.json"); report.phase = "complete"; report.success = true; return true;
}

std::vector<StaticAssetCatalogEntry> enumerateStaticParticleAssets(const fs::path& inputsRoot, const fs::path& outputRoot) {
	std::vector<StaticAssetCatalogEntry> result;
	auto scan = [&](const fs::path& root, const char* source) {
		std::error_code error; if (!fs::is_directory(root, error)) return;
		for (const fs::directory_entry& entry : fs::recursive_directory_iterator(root, error)) {
			if (error) break; if (!entry.is_regular_file(error)) continue;
			const std::string filename = entry.path().filename().string();
			if (filename.size() < 10u || filename.substr(filename.size() - 10u) != ".vspa.json") continue;
			StaticParticleAsset asset; VspaLoadReport report; const bool valid = loadVspaManifest(entry.path(), asset, report);
			StaticAssetCatalogEntry item; item.displayName = asset.name.empty() ? entry.path().stem().stem().string() : asset.name; item.source = source; item.manifestPath = entry.path(); item.valid = valid; item.validationMessage = valid ? "VALID" : (report.errors.empty() ? "INVALID" : report.errors.front()); result.push_back(std::move(item));
		}
	};
	scan(inputsRoot, "INPUT"); scan(outputRoot, "OUTPUT");
	std::sort(result.begin(), result.end(), [](const StaticAssetCatalogEntry& a, const StaticAssetCatalogEntry& b) { if (a.displayName != b.displayName) return a.displayName < b.displayName; return a.manifestPath < b.manifestPath; }); return result;
}

} // namespace vitru
