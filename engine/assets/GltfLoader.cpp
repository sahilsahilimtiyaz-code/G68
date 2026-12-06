#include "engine/assets/GltfLoader.hpp"
#include "engine/gameplay/WeaponViewmodel.hpp"

#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <variant>

namespace g68 {

namespace {

template <class... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};

AABB computeLocalAABB(const Vertex* verts, size_t count) noexcept {
    AABB box;
    box.min[0] = box.min[1] = box.min[2] = std::numeric_limits<f32>::max();
    box.max[0] = box.max[1] = box.max[2] = std::numeric_limits<f32>::lowest();
    for (size_t i = 0; i < count; ++i) {
        const glm::vec3& p = verts[i].pos;
        box.min[0] = std::min(box.min[0], p.x);
        box.min[1] = std::min(box.min[1], p.y);
        box.min[2] = std::min(box.min[2], p.z);
        box.max[0] = std::max(box.max[0], p.x);
        box.max[1] = std::max(box.max[1], p.y);
        box.max[2] = std::max(box.max[2], p.z);
    }
    return box;
}

AABB transformAABB(const AABB& local, const glm::mat4& m) noexcept {
    AABB world;
    world.min[0] = world.min[1] = world.min[2] = std::numeric_limits<f32>::max();
    world.max[0] = world.max[1] = world.max[2] = std::numeric_limits<f32>::lowest();
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 corner(
            (i & 1) ? local.max[0] : local.min[0],
            (i & 2) ? local.max[1] : local.min[1],
            (i & 4) ? local.max[2] : local.min[2]
        );
        const glm::vec3 tp = glm::vec3(m * glm::vec4(corner, 1.0f));
        world.min[0] = std::min(world.min[0], tp.x);
        world.min[1] = std::min(world.min[1], tp.y);
        world.min[2] = std::min(world.min[2], tp.z);
        world.max[0] = std::max(world.max[0], tp.x);
        world.max[1] = std::max(world.max[1], tp.y);
        world.max[2] = std::max(world.max[2], tp.z);
    }
    return world;
}

// Compute Gram-Schmidt orthogonalized tangents with proper bitangent handedness (w = +/-1)
// so mirrored normal maps on textured glTF weapons render without inverted lighting.
void computeFallbackTangents(std::vector<Vertex>& verts, const std::vector<u32>& indices, u32 firstIdx, u32 idxCount) {
    std::vector<glm::vec3> tanAccum(verts.size(), glm::vec3(0.0f));
    std::vector<glm::vec3> bitanAccum(verts.size(), glm::vec3(0.0f));

    for (u32 i = 0; i + 2 < idxCount; i += 3) {
        const u32 i0 = indices[firstIdx + i + 0];
        const u32 i1 = indices[firstIdx + i + 1];
        const u32 i2 = indices[firstIdx + i + 2];
        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) {
            continue;
        }
        const glm::vec3 e1 = verts[i1].pos - verts[i0].pos;
        const glm::vec3 e2 = verts[i2].pos - verts[i0].pos;
        const glm::vec2 duv1 = verts[i1].uv0 - verts[i0].uv0;
        const glm::vec2 duv2 = verts[i2].uv0 - verts[i0].uv0;
        const f32 det = duv1.x * duv2.y - duv2.x * duv1.y;
        if (std::abs(det) < 1e-8f) {
            continue;
        }
        const f32 invDet = 1.0f / det;
        const glm::vec3 t = (e1 * duv2.y - e2 * duv1.y) * invDet;
        const glm::vec3 b = (e2 * duv1.x - e1 * duv2.x) * invDet;
        tanAccum[i0] += t;
        tanAccum[i1] += t;
        tanAccum[i2] += t;
        bitanAccum[i0] += b;
        bitanAccum[i1] += b;
        bitanAccum[i2] += b;
    }

    for (size_t i = 0; i < verts.size(); ++i) {
        const glm::vec3 n = glm::normalize(verts[i].normal);
        verts[i].normal = n;
        glm::vec3 t = tanAccum[i] - n * glm::dot(n, tanAccum[i]);
        if (glm::dot(t, t) > 1e-6f) {
            t = glm::normalize(t);
            const f32 handedness = (glm::dot(glm::cross(n, t), bitanAccum[i]) < 0.0f) ? -1.0f : 1.0f;
            verts[i].tangent = glm::vec4(t, handedness);
        } else {
            const glm::vec3 up = (std::abs(n.y) < 0.99f) ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
            verts[i].tangent = glm::vec4(glm::normalize(glm::cross(up, n)), 1.0f);
        }
    }
}

std::string resolveParentDir(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return (slash == std::string::npos) ? "" : path.substr(0, slash + 1);
}

std::string toLowerAscii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

} // namespace

bool GltfLoader::loadFromAsset(const PlatformServices& platform,
                               const std::string& relativePath,
                               bool astcSupported,
                               bool asViewmodel,
                               i32 defaultLightmapTexIdx,
                               LoadedSceneData& outScene) {
    std::vector<u8> rawBytes;
    if (!platform.readBinaryAsset(relativePath, rawBytes) || rawBytes.empty()) {
        return false;
    }

    auto dataResult = fastgltf::GltfDataBuffer::FromBytes(
        reinterpret_cast<const std::byte*>(rawBytes.data()), rawBytes.size());
    if (dataResult.error() != fastgltf::Error::None) {
        return false;
    }

    fastgltf::Parser parser;
    constexpr auto kOptions = fastgltf::Options::LoadExternalBuffers |
                              fastgltf::Options::DecomposeNodeMatrices;
    auto assetResult = parser.loadGltf(dataResult.get(), ".", kOptions);
    if (assetResult.error() != fastgltf::Error::None) {
        return false;
    }
    const fastgltf::Asset& asset = assetResult.get();
    const std::string baseDir = resolveParentDir(relativePath);

    auto decodeImage = [&](const fastgltf::Image& img, bool srgb) -> ImageData {
        ImageData decoded = TextureLoader::makeSolidColor(255, 255, 255, 255, srgb);
        std::visit(Overloaded{
            [&](const fastgltf::sources::Array& arr) {
                const u8* ptr = reinterpret_cast<const u8*>(arr.bytes.data());
                if (!TextureLoader::parseKtx2(ptr, arr.bytes.size(), srgb, decoded)) {
                    TextureLoader::parseStb(ptr, arr.bytes.size(), srgb, decoded);
                }
            },
            [&](const fastgltf::sources::Vector& vec) {
                const u8* ptr = reinterpret_cast<const u8*>(vec.bytes.data());
                if (!TextureLoader::parseKtx2(ptr, vec.bytes.size(), srgb, decoded)) {
                    TextureLoader::parseStb(ptr, vec.bytes.size(), srgb, decoded);
                }
            },
            [&](const fastgltf::sources::BufferView& view) {
                const auto& bv = asset.bufferViews[view.bufferViewIndex];
                const auto& buf = asset.buffers[bv.bufferIndex];
                if (const auto* arr = std::get_if<fastgltf::sources::Array>(&buf.data)) {
                    const u8* ptr = reinterpret_cast<const u8*>(arr->bytes.data()) + bv.byteOffset;
                    if (!TextureLoader::parseKtx2(ptr, bv.byteLength, srgb, decoded)) {
                        TextureLoader::parseStb(ptr, bv.byteLength, srgb, decoded);
                    }
                } else if (const auto* vec = std::get_if<fastgltf::sources::Vector>(&buf.data)) {
                    const u8* ptr = reinterpret_cast<const u8*>(vec->bytes.data()) + bv.byteOffset;
                    if (!TextureLoader::parseKtx2(ptr, bv.byteLength, srgb, decoded)) {
                        TextureLoader::parseStb(ptr, bv.byteLength, srgb, decoded);
                    }
                }
            },
            [&](const fastgltf::sources::URI& uri) {
                const std::string rel(uri.uri.path().begin(), uri.uri.path().end());
                TextureLoader::loadFromAsset(platform, baseDir + rel, srgb, astcSupported, decoded);
            },
            [](const auto&) {}
        }, img.data);
        return decoded;
    };

    // Track sRGB hints per image index (glTF spec: only baseColor & emissive are sRGB;
    // normal, metallicRoughness (G=roughness, B=metallic), and occlusion are linear UNORM).
    std::vector<bool> imageIsSrgb(asset.images.size(), false);
    for (const auto& mat : asset.materials) {
        if (mat.pbrData.baseColorTexture.has_value()) {
            const auto& tex = asset.textures[mat.pbrData.baseColorTexture->textureIndex];
            if (tex.imageIndex.has_value() && *tex.imageIndex < imageIsSrgb.size()) {
                imageIsSrgb[*tex.imageIndex] = true;
            }
        }
        if (mat.emissiveTexture.has_value()) {
            const auto& tex = asset.textures[mat.emissiveTexture->textureIndex];
            if (tex.imageIndex.has_value() && *tex.imageIndex < imageIsSrgb.size()) {
                imageIsSrgb[*tex.imageIndex] = true;
            }
        }
    }

    const u32 texBase = static_cast<u32>(outScene.textures.size());
    for (size_t i = 0; i < asset.images.size(); ++i) {
        outScene.textures.push_back(decodeImage(asset.images[i], imageIsSrgb[i]));
    }

    auto resolveTex = [&](const auto& optTexInfo) -> i32 {
        if (!optTexInfo.has_value()) {
            return -1;
        }
        const auto& tex = asset.textures[optTexInfo->textureIndex];
        if (!tex.imageIndex.has_value()) {
            return -1;
        }
        return static_cast<i32>(texBase + *tex.imageIndex);
    };

    const u32 matBase = static_cast<u32>(outScene.materials.size());
    for (const auto& mat : asset.materials) {
        MaterialDesc md;
        const auto& pbr = mat.pbrData;
        md.baseColorFactor = glm::vec4(pbr.baseColorFactor[0], pbr.baseColorFactor[1],
                                       pbr.baseColorFactor[2], pbr.baseColorFactor[3]);
        md.metallicFactor = pbr.metallicFactor;
        md.roughnessFactor = pbr.roughnessFactor;
        md.emissiveFactor = glm::vec3(mat.emissiveFactor[0], mat.emissiveFactor[1], mat.emissiveFactor[2]);
        md.emissiveStrength = 1.0f;
        md.alphaCutoff = mat.alphaCutoff;
        md.albedoTexIndex = resolveTex(pbr.baseColorTexture);
        md.normalTexIndex = resolveTex(mat.normalTexture);
        md.mrTexIndex = resolveTex(pbr.metallicRoughnessTexture);
        md.occlusionTexIndex = resolveTex(mat.occlusionTexture);
        md.emissiveTexIndex = resolveTex(mat.emissiveTexture);
        md.lightmapTexIndex = asViewmodel ? -1 : defaultLightmapTexIdx;
        if (mat.occlusionTexture.has_value()) {
            md.occlusionStrength = mat.occlusionTexture->strength;
        }

        if (asViewmodel) {
            const std::string mname = toLowerAscii(std::string(mat.name.begin(), mat.name.end()));
            const bool isUntexturedFlat = (md.albedoTexIndex < 0 && md.mrTexIndex < 0);

            if (isUntexturedFlat) {
                // Promote untextured flat weapon kit materials to physically calibrated
                // anodized aluminum, parkerized/brushed steel, matte tactical polymer, and brass.
                if (mname.find("brass") != std::string::npos || mname.find("yellow") != std::string::npos) {
                    md.baseColorFactor = {0.86f, 0.65f, 0.24f, 1.0f};
                    md.metallicFactor = 0.94f;
                    md.roughnessFactor = 0.25f;
                    md.surfaceClass = 5;
                    md.detailStrength = 0.35f;
                    md.edgeWear = 0.20f;
                    md.grainScale = 280.0f;
                } else if (mname.find("brown") != std::string::npos || mname.find("wood") != std::string::npos ||
                           mname.find("fde") != std::string::npos || mname.find("tan") != std::string::npos) {
                    md.baseColorFactor = {0.16f, 0.125f, 0.088f, 1.0f};
                    md.metallicFactor = 0.05f;
                    md.roughnessFactor = 0.66f;
                    md.surfaceClass = 2;
                    md.detailStrength = 0.78f;
                    md.edgeWear = 0.24f;
                    md.grainScale = 270.0f;
                } else if (mname.find("white") != std::string::npos) {
                    md.baseColorFactor = {0.74f, 0.76f, 0.79f, 1.0f};
                    md.metallicFactor = 0.10f;
                    md.roughnessFactor = 0.48f;
                    md.surfaceClass = 2;
                    md.detailStrength = 0.28f;
                    md.edgeWear = 0.10f;
                    md.grainScale = 220.0f;
                } else if (mname.find("grey_dark") != std::string::npos && mname.find("darker") == std::string::npos) {
                    // Machined brushed steel hardware (pins, bolt accents, muzzle brake)
                    md.baseColorFactor = {0.34f, 0.36f, 0.395f, 1.0f};
                    md.metallicFactor = 0.90f;
                    md.roughnessFactor = 0.39f;
                    md.surfaceClass = 1;
                    md.detailStrength = 0.85f;
                    md.edgeWear = 0.65f;
                    md.grainScale = 260.0f;
                } else if (mname.find("grey") != std::string::npos || mname.find("gray") != std::string::npos ||
                           mname.find("steel") != std::string::npos || mname.find("metal") != std::string::npos) {
                    // Parkerized steel barrel / bolt carrier / gas block
                    md.baseColorFactor = {0.22f, 0.235f, 0.258f, 1.0f};
                    md.metallicFactor = 0.86f;
                    md.roughnessFactor = 0.45f;
                    md.surfaceClass = 1;
                    md.detailStrength = 0.90f;
                    md.edgeWear = 0.68f;
                    md.grainScale = 240.0f;
                } else if (mname.find("lighter") != std::string::npos || mname.find("polymer") != std::string::npos ||
                           mname.find("grip") != std::string::npos || mname.find("plastic") != std::string::npos) {
                    // Matte glass-filled nylon tactical polymer (handguard accents, grip, stock, mag)
                    md.baseColorFactor = {0.068f, 0.072f, 0.079f, 1.0f};
                    md.metallicFactor = 0.06f;
                    md.roughnessFactor = 0.66f;
                    md.surfaceClass = 2;
                    md.detailStrength = 0.86f;
                    md.edgeWear = 0.28f;
                    md.grainScale = 300.0f;
                } else {
                    // Type-III hardcoat matte anodized gunmetal receiver & rails
                    md.baseColorFactor = {0.155f, 0.165f, 0.186f, 1.0f};
                    md.metallicFactor = 0.80f;
                    md.roughnessFactor = 0.50f;
                    md.surfaceClass = 1;
                    md.detailStrength = 0.92f;
                    md.edgeWear = 0.72f;
                    md.grainScale = 230.0f;
                }
            } else {
                // Textured PBR viewmodel (e.g. high-detail Sketchfab rifle with 2K albedo/normal/MR):
                // preserve authored PBR textures and apply subtle high-frequency micro-grain + edge wear.
                md.surfaceClass = (md.metallicFactor >= 0.35f || md.mrTexIndex >= 0) ? 1u : 2u;
                md.detailStrength = (md.normalTexIndex >= 0) ? 0.24f : 0.55f;
                md.edgeWear = 0.22f;
                md.grainScale = 260.0f;
            }
        }
        outScene.materials.push_back(md);
    }

    auto classifyJointName = [](const std::string& name) -> WeaponPartRole {
        const std::string lower = toLowerAscii(name);
        if (lower.find("rear sight") != std::string::npos ||
            lower.find("front sight") != std::string::npos ||
            lower.find("ironsight") != std::string::npos ||
            lower.find("iron sight") != std::string::npos) {
            return WeaponPartRole::IronSights;
        }
        if (lower.find("magazine release") == std::string::npos && lower.find("magazine") != std::string::npos) {
            return WeaponPartRole::Magazine;
        }
        if (lower.find("charging handle") != std::string::npos) {
            return WeaponPartRole::ChargingHandle;
        }
        if (lower.find("bolt release") == std::string::npos &&
            (lower.find("bolt") != std::string::npos || lower.find("dust cover") != std::string::npos)) {
            return WeaponPartRole::Bolt;
        }
        if (lower.find("trigger") != std::string::npos) {
            return WeaponPartRole::Trigger;
        }
        return WeaponPartRole::Body;
    };

    std::vector<WeaponPartRole> skinJointRoles;
    if (asViewmodel && !asset.skins.empty()) {
        const auto& joints = asset.skins[0].joints;
        skinJointRoles.resize(joints.size(), WeaponPartRole::Body);
        for (size_t ji = 0; ji < joints.size(); ++ji) {
            const size_t nid = joints[ji];
            if (nid < asset.nodes.size()) {
                skinJointRoles[ji] = classifyJointName(std::string(asset.nodes[nid].name.begin(), asset.nodes[nid].name.end()));
            }
        }
    }

    struct PrimMeta {
        u32 submeshIdx = 0;
        bool hasUv1 = false;
        WeaponPartRole role = WeaponPartRole::Body;
    };
    std::vector<std::vector<PrimMeta>> meshToSubmeshes(asset.meshes.size());

    for (size_t mIdx = 0; mIdx < asset.meshes.size(); ++mIdx) {
        for (const auto& prim : asset.meshes[mIdx].primitives) {
            if (prim.type != fastgltf::PrimitiveType::Triangles) {
                continue;
            }
            const auto posIt = prim.findAttribute("POSITION");
            if (posIt == prim.attributes.end()) {
                continue;
            }

            const auto& posAcc = asset.accessors[posIt->accessorIndex];
            const size_t vertCount = posAcc.count;
            std::vector<Vertex> localVerts(vertCount);
            for (auto& v : localVerts) {
                v.normal = {0.0f, 1.0f, 0.0f};
                v.uv0 = {0.0f, 0.0f};
                v.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
                v.uv1 = {0.0f, 0.0f};
            }

            fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
                asset, posAcc, [&](fastgltf::math::fvec3 p, size_t idx) {
                    localVerts[idx].pos = {p.x(), p.y(), p.z()};
                });

            if (const auto normIt = prim.findAttribute("NORMAL"); normIt != prim.attributes.end()) {
                fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(
                    asset, asset.accessors[normIt->accessorIndex], [&](fastgltf::math::fvec3 n, size_t idx) {
                        localVerts[idx].normal = {n.x(), n.y(), n.z()};
                    });
            }
            if (const auto uvIt = prim.findAttribute("TEXCOORD_0"); uvIt != prim.attributes.end()) {
                fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec2>(
                    asset, asset.accessors[uvIt->accessorIndex], [&](fastgltf::math::fvec2 uv, size_t idx) {
                        localVerts[idx].uv0 = {uv.x(), uv.y()};
                        localVerts[idx].uv1 = {uv.x(), uv.y()};
                    });
            }

            bool hasUv1 = false;
            if (const auto uv1It = prim.findAttribute("TEXCOORD_1"); uv1It != prim.attributes.end()) {
                hasUv1 = true;
                fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec2>(
                    asset, asset.accessors[uv1It->accessorIndex], [&](fastgltf::math::fvec2 uv, size_t idx) {
                        localVerts[idx].uv1 = {uv.x(), uv.y()};
                    });
            }

            std::vector<u32> localIndices;
            if (prim.indicesAccessor.has_value()) {
                const auto& idxAcc = asset.accessors[*prim.indicesAccessor];
                localIndices.reserve(idxAcc.count);
                fastgltf::iterateAccessor<u32>(asset, idxAcc, [&](u32 indexVal) {
                    localIndices.push_back(indexVal);
                });
            } else {
                localIndices.resize(vertCount);
                for (u32 i = 0; i < static_cast<u32>(vertCount); ++i) {
                    localIndices[i] = i;
                }
            }

            if (const auto tanIt = prim.findAttribute("TANGENT"); tanIt != prim.attributes.end()) {
                fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec4>(
                    asset, asset.accessors[tanIt->accessorIndex], [&](fastgltf::math::fvec4 t, size_t idx) {
                        localVerts[idx].tangent = {t.x(), t.y(), t.z(), t.w()};
                    });
            } else {
                computeFallbackTangents(localVerts, localIndices, 0, static_cast<u32>(localIndices.size()));
            }

            if (outScene.materials.empty()) {
                outScene.materials.push_back(MaterialDesc{});
            }
            const u32 matIdx = prim.materialIndex.has_value()
                ? (matBase + static_cast<u32>(*prim.materialIndex))
                : 0u;
            const auto jointsIt = prim.findAttribute("JOINTS_0");

            if (asViewmodel && !skinJointRoles.empty() && jointsIt != prim.attributes.end()) {
                std::vector<WeaponPartRole> vertRoles(vertCount, WeaponPartRole::Body);
                fastgltf::iterateAccessorWithIndex<fastgltf::math::u16vec4>(
                    asset, asset.accessors[jointsIt->accessorIndex], [&](fastgltf::math::u16vec4 j4, size_t idx) {
                        if (j4.x() < skinJointRoles.size()) {
                            vertRoles[idx] = skinJointRoles[j4.x()];
                        }
                    });

                constexpr size_t kBucketCount = 6; // Body, Magazine, Bolt, ChargingHandle, Trigger, IronSights
                std::vector<u32> bucketTris[kBucketCount];
                for (size_t i = 0; i + 2 < localIndices.size(); i += 3) {
                    const u32 i0 = localIndices[i + 0];
                    const u32 i1 = localIndices[i + 1];
                    const u32 i2 = localIndices[i + 2];
                    const size_t rIdx = (i0 < vertCount && static_cast<size_t>(vertRoles[i0]) < kBucketCount)
                        ? static_cast<size_t>(vertRoles[i0])
                        : 0u;
                    bucketTris[rIdx].push_back(i0);
                    bucketTris[rIdx].push_back(i1);
                    bucketTris[rIdx].push_back(i2);
                }

                std::vector<i32> remap(vertCount, -1);
                for (size_t rIdx = 0; rIdx < kBucketCount; ++rIdx) {
                    if (bucketTris[rIdx].empty()) {
                        continue;
                    }
                    // Suppress blocky iron sights on skinned weapons so the tactical holographic optic is unobstructed
                    if (static_cast<WeaponPartRole>(rIdx) == WeaponPartRole::IronSights) {
                        continue;
                    }
                    std::fill(remap.begin(), remap.end(), -1);
                    const u32 baseVert = static_cast<u32>(outScene.vertices.size());
                    const u32 firstIndex = static_cast<u32>(outScene.indices.size());
                    u32 localNext = 0;
                    for (const u32 oldIdx : bucketTris[rIdx]) {
                        if (oldIdx >= vertCount) {
                            continue;
                        }
                        if (remap[oldIdx] < 0) {
                            remap[oldIdx] = static_cast<i32>(localNext++);
                            outScene.vertices.push_back(localVerts[oldIdx]);
                        }
                        outScene.indices.push_back(static_cast<u32>(remap[oldIdx]));
                    }
                    const u32 addedIdxCount = static_cast<u32>(outScene.indices.size()) - firstIndex;
                    MeshSubmesh sub;
                    sub.firstIndex = firstIndex;
                    sub.indexCount = addedIdxCount;
                    sub.vertexOffset = static_cast<i32>(baseVert);
                    sub.materialIndex = matIdx;
                    sub.localBounds = computeLocalAABB(outScene.vertices.data() + baseVert, localNext);
                    const u32 subIdx = static_cast<u32>(outScene.submeshes.size());
                    outScene.submeshes.push_back(sub);
                    meshToSubmeshes[mIdx].push_back({subIdx, hasUv1, static_cast<WeaponPartRole>(rIdx)});
                }
            } else {
                const u32 baseVert = static_cast<u32>(outScene.vertices.size());
                const u32 firstIndex = static_cast<u32>(outScene.indices.size());
                outScene.vertices.insert(outScene.vertices.end(), localVerts.begin(), localVerts.end());
                outScene.indices.insert(outScene.indices.end(), localIndices.begin(), localIndices.end());

                MeshSubmesh sub;
                sub.firstIndex = firstIndex;
                sub.indexCount = static_cast<u32>(localIndices.size());
                sub.vertexOffset = static_cast<i32>(baseVert);
                sub.materialIndex = matIdx;
                sub.localBounds = computeLocalAABB(localVerts.data(), localVerts.size());
                const u32 subIdx = static_cast<u32>(outScene.submeshes.size());
                outScene.submeshes.push_back(sub);
                meshToSubmeshes[mIdx].push_back({subIdx, hasUv1, WeaponPartRole::Body});
            }
        }
    }

    // Track named weapon joint/socket anchors (captured in raw glTF scene space before auto-fit)
    struct RawWeaponAnchors {
        bool hasScope = false;
        bool hasMuzzle = false;
        bool hasTrigger = false;
        bool hasBottomRail = false;
        bool hasMag = false;
        bool hasChargingHandle = false;
        glm::vec3 scopePos{0.0f};
        glm::vec3 muzzlePos{0.0f};
        glm::vec3 triggerPos{0.0f};
        glm::vec3 bottomRailPos{0.0f};
        glm::vec3 magPos{0.0f};
        glm::vec3 chargingHandlePos{0.0f};
    } rawAnchors{};

    const size_t vmStartIdx = outScene.viewmodelParts.size();
    const size_t sceneIdx = asset.defaultScene.value_or(0);
    if (sceneIdx < asset.scenes.size()) {
        fastgltf::iterateSceneNodes(asset, sceneIdx, fastgltf::math::fmat4x4(1.0f),
            [&](const fastgltf::Node& node, const fastgltf::math::fmat4x4& matrix) {
                glm::mat4 glmMat(1.0f);
                for (int c = 0; c < 4; ++c) {
                    for (int r = 0; r < 4; ++r) {
                        glmMat[c][r] = matrix[c][r];
                    }
                }

                if (asViewmodel && !node.name.empty()) {
                    const std::string lname = toLowerAscii(std::string(node.name.begin(), node.name.end()));
                    const glm::vec3 nodePos(glmMat[3]);
                    if (lname.find("attach_scope") != std::string::npos || lname.find("optic") != std::string::npos) {
                        rawAnchors.hasScope = true;
                        rawAnchors.scopePos = nodePos;
                    } else if (lname.find("attach_muzzle") != std::string::npos || lname == "muzzle") {
                        rawAnchors.hasMuzzle = true;
                        rawAnchors.muzzlePos = nodePos;
                    } else if (lname == "trigger" || lname.find("trigger") != std::string::npos) {
                        rawAnchors.hasTrigger = true;
                        rawAnchors.triggerPos = nodePos;
                    } else if (lname.find("attach_rail.bottom") != std::string::npos || lname.find("foregrip") != std::string::npos) {
                        rawAnchors.hasBottomRail = true;
                        rawAnchors.bottomRailPos = nodePos;
                    } else if (lname == "magazine") {
                        rawAnchors.hasMag = true;
                        rawAnchors.magPos = nodePos;
                    } else if (lname.find("charging handle") != std::string::npos) {
                        rawAnchors.hasChargingHandle = true;
                        rawAnchors.chargingHandlePos = nodePos;
                    }
                }

                if (!node.meshIndex.has_value()) {
                    return;
                }
                for (const PrimMeta& pm : meshToSubmeshes[*node.meshIndex]) {
                    const MeshSubmesh& sub = outScene.submeshes[pm.submeshIdx];
                    SceneInstance inst;
                    inst.model = glmMat;
                    inst.submeshIndex = pm.submeshIdx;
                    inst.materialIndex = sub.materialIndex;
                    inst.worldBounds = transformAABB(sub.localBounds, glmMat);
                    inst.castsShadow = !asViewmodel;
                    inst.useLightmap = (!asViewmodel) && (pm.hasUv1 || defaultLightmapTexIdx >= 0);
                    inst.isViewmodel = asViewmodel;
                    inst.partRole = pm.role;

                    if (asViewmodel) {
                        outScene.viewmodelParts.push_back(inst);
                    } else {
                        outScene.instances.push_back(inst);
                        // Extract world-space static collision triangles for Jolt MeshShape
                        for (u32 i = 0; i + 2 < sub.indexCount; i += 3) {
                            const u32 ia = static_cast<u32>(sub.vertexOffset) + outScene.indices[sub.firstIndex + i + 0];
                            const u32 ib = static_cast<u32>(sub.vertexOffset) + outScene.indices[sub.firstIndex + i + 1];
                            const u32 ic = static_cast<u32>(sub.vertexOffset) + outScene.indices[sub.firstIndex + i + 2];
                            outScene.collisionTriangles.push_back({
                                glm::vec3(glmMat * glm::vec4(outScene.vertices[ia].pos, 1.0f)),
                                glm::vec3(glmMat * glm::vec4(outScene.vertices[ib].pos, 1.0f)),
                                glm::vec3(glmMat * glm::vec4(outScene.vertices[ic].pos, 1.0f)),
                            });
                        }
                    }
                }
            });
    }

    // Auto-fit & align imported .glb weapon viewmodel (~0.78m longest axis, barrel -> -Z, grip/receiver pivot)
    if (asViewmodel && outScene.viewmodelParts.size() > vmStartIdx) {
        AABB combined{};
        combined.min[0] = combined.min[1] = combined.min[2] = std::numeric_limits<f32>::max();
        combined.max[0] = combined.max[1] = combined.max[2] = std::numeric_limits<f32>::lowest();
        for (size_t i = vmStartIdx; i < outScene.viewmodelParts.size(); ++i) {
            const AABB& b = outScene.viewmodelParts[i].worldBounds;
            for (int a = 0; a < 3; ++a) {
                combined.min[a] = std::min(combined.min[a], b.min[a]);
                combined.max[a] = std::max(combined.max[a], b.max[a]);
            }
        }

        const ViewmodelAlignmentConfig cfg{};
        const glm::vec3 ext(
            combined.max[0] - combined.min[0],
            combined.max[1] - combined.min[1],
            combined.max[2] - combined.min[2]);
        const f32 longestAxis = std::max({ext.x, ext.y, ext.z, 1e-4f});
        const f32 normScale = cfg.targetLongestAxisMeters / longestAxis;

        // Rotate longest axis to forward -Z in view space
        glm::mat4 axisAlign(1.0f);
        if (ext.x >= ext.y && ext.x >= ext.z) {
            axisAlign = glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), {0.0f, 1.0f, 0.0f});
        } else if (ext.y >= ext.x && ext.y >= ext.z) {
            axisAlign = glm::rotate(glm::mat4(1.0f), glm::radians(-90.0f), {1.0f, 0.0f, 0.0f});
        }

        const glm::mat4 preMat = axisAlign * glm::scale(glm::mat4(1.0f), glm::vec3(normScale));
        const AABB scaledBounds = transformAABB(combined, preMat);
        // Center pivot near receiver/grip (X center, slightly below vertical mid, 32% from rear toward muzzle)
        const glm::vec3 pivot(
            (scaledBounds.min[0] + scaledBounds.max[0]) * 0.5f,
            glm::mix(scaledBounds.min[1], scaledBounds.max[1], 0.38f),
            glm::mix(scaledBounds.max[2], scaledBounds.min[2], 0.32f));

        glm::mat4 tweakMat(1.0f);
        tweakMat = glm::translate(tweakMat, cfg.localOffset);
        tweakMat = glm::rotate(tweakMat, glm::radians(cfg.yawOffsetDeg), {0.0f, 1.0f, 0.0f});
        tweakMat = glm::rotate(tweakMat, glm::radians(cfg.pitchOffsetDeg), {1.0f, 0.0f, 0.0f});
        tweakMat = glm::rotate(tweakMat, glm::radians(cfg.rollOffsetDeg), {0.0f, 0.0f, 1.0f});

        const glm::mat4 fitTransform = tweakMat * glm::translate(glm::mat4(1.0f), -pivot) * preMat;

        AABB finalBounds{};
        finalBounds.min[0] = finalBounds.min[1] = finalBounds.min[2] = std::numeric_limits<f32>::max();
        finalBounds.max[0] = finalBounds.max[1] = finalBounds.max[2] = std::numeric_limits<f32>::lowest();
        bool hasBoltBounds = false;
        AABB boltBounds{};
        boltBounds.min[0] = boltBounds.min[1] = boltBounds.min[2] = std::numeric_limits<f32>::max();
        boltBounds.max[0] = boltBounds.max[1] = boltBounds.max[2] = std::numeric_limits<f32>::lowest();

        for (size_t i = vmStartIdx; i < outScene.viewmodelParts.size(); ++i) {
            SceneInstance& part = outScene.viewmodelParts[i];
            part.model = fitTransform * part.model;
            part.worldBounds = transformAABB(outScene.submeshes[part.submeshIndex].localBounds, part.model);
            for (int a = 0; a < 3; ++a) {
                finalBounds.min[a] = std::min(finalBounds.min[a], part.worldBounds.min[a]);
                finalBounds.max[a] = std::max(finalBounds.max[a], part.worldBounds.max[a]);
            }
            if (part.partRole == WeaponPartRole::Bolt) {
                hasBoltBounds = true;
                for (int a = 0; a < 3; ++a) {
                    boltBounds.min[a] = std::min(boltBounds.min[a], part.worldBounds.min[a]);
                    boltBounds.max[a] = std::max(boltBounds.max[a], part.worldBounds.max[a]);
                }
            }
        }

        const f32 centerX = (finalBounds.min[0] + finalBounds.max[0]) * 0.5f;
        auto xformPoint = [&](glm::vec3 p) -> glm::vec3 {
            return glm::vec3(fitTransform * glm::vec4(p, 1.0f));
        };

        if (rawAnchors.hasMuzzle) {
            const glm::vec3 mp = xformPoint(rawAnchors.muzzlePos);
            outScene.weaponMuzzleLocalPos = {mp.x, mp.y, std::min(mp.z, finalBounds.min[2])};
        } else {
            outScene.weaponMuzzleLocalPos = {
                centerX,
                glm::mix(finalBounds.min[1], finalBounds.max[1], 0.72f),
                finalBounds.min[2]
            };
        }

        if (hasBoltBounds) {
            outScene.weaponEjectionPortLocalPos = {
                boltBounds.max[0] + 0.010f,
                (boltBounds.min[1] + boltBounds.max[1]) * 0.5f,
                (boltBounds.min[2] + boltBounds.max[2]) * 0.5f
            };
        } else {
            outScene.weaponEjectionPortLocalPos = {
                finalBounds.max[0] + 0.006f,
                glm::mix(finalBounds.min[1], finalBounds.max[1], 0.72f),
                glm::mix(finalBounds.max[2], finalBounds.min[2], 0.44f)
            };
        }

        // Exact top Picatinny rail mount for holographic optic
        if (rawAnchors.hasScope) {
            outScene.weaponOpticMountLocalPos = xformPoint(rawAnchors.scopePos);
            outScene.hasWeaponOpticMount = true;
        } else {
            outScene.weaponOpticMountLocalPos = {
                centerX,
                finalBounds.max[1] - 0.004f,
                glm::mix(finalBounds.max[2], finalBounds.min[2], 0.48f)
            };
            outScene.hasWeaponOpticMount = true;
        }

        // Right-hand pistol grip anchor (just behind/below trigger)
        if (rawAnchors.hasTrigger) {
            const glm::vec3 tp = xformPoint(rawAnchors.triggerPos);
            outScene.weaponRightHandAnchor = tp + glm::vec3(0.0f, -0.028f, 0.044f);
        } else {
            outScene.weaponRightHandAnchor = {
                centerX,
                glm::mix(finalBounds.min[1], finalBounds.max[1], 0.45f),
                glm::mix(finalBounds.max[2], finalBounds.min[2], 0.34f)
            };
        }

        // Left-hand C-clamp handguard support anchor
        if (rawAnchors.hasBottomRail) {
            outScene.weaponLeftHandAnchor = xformPoint(rawAnchors.bottomRailPos);
        } else {
            outScene.weaponLeftHandAnchor = {
                centerX,
                glm::mix(finalBounds.min[1], finalBounds.max[1], 0.66f),
                glm::mix(finalBounds.max[2], finalBounds.min[2], 0.72f)
            };
        }

        // Magazine & charging handle anchors for animated left-hand reload IK
        if (rawAnchors.hasMag) {
            outScene.weaponMagAnchor = xformPoint(rawAnchors.magPos) + glm::vec3(0.0f, -0.055f, 0.0f);
        } else {
            outScene.weaponMagAnchor = {
                centerX,
                glm::mix(finalBounds.min[1], finalBounds.max[1], 0.35f),
                glm::mix(finalBounds.max[2], finalBounds.min[2], 0.50f)
            };
        }

        if (rawAnchors.hasChargingHandle) {
            outScene.weaponChargingHandleAnchor = xformPoint(rawAnchors.chargingHandlePos);
        } else {
            outScene.weaponChargingHandleAnchor = {
                centerX,
                outScene.weaponOpticMountLocalPos.y - 0.004f,
                glm::mix(finalBounds.max[2], finalBounds.min[2], 0.32f)
            };
        }
    }

    const size_t slash = relativePath.find_last_of('/');
    std::string shortName = (slash == std::string::npos) ? relativePath : relativePath.substr(slash + 1);
    for (char& ch : shortName) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    if (asViewmodel) {
        outScene.loadedWeaponName = shortName;
    } else {
        outScene.loadedMapName = shortName;
    }
    return true;
}

} // namespace g68
