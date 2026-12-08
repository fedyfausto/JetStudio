#pragma once
#include "runtime.hpp"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// glTF 2.0 (.glb, or .gltf with its .bin files), editor and exporter only: devices get the meshes, skeletons and
// animations already converted in the .jetpack.
namespace jetstudio{

    struct GltfImportOptions{
        // file units to metres
        float scale = 1;
        bool generate_lods = true;
        // percent of the triangles kept, as for OBJ models
        uint32_t reduce = 100;
    };

    // An image of the model: embedded (bytes and mime type) or a file next to it (uri).
    struct GltfImage{ std::string name, mime, uri; std::vector<uint8_t> bytes; };

    struct GltfMaterial{
        std::string name;
        // baseColorFactor in sRGB, as the Inspector shows colours
        uint32_t color = 0xffffff;
        float alpha = 1;
        // index in GltfModel::images, -1 for none
        int image = -1;
        // KHR_materials_unlit
        bool unlit = false;
    };

    // One primitive, or for a skinned one the triangles that follow one bone (rigid skinning, as on the PlayStation):
    // then the vertices are in that bone's space and `bone` is its index in the skin's skeleton.
    struct GltfPart{ std::string name; int material = -1, skin = -1, bone = -1; MeshAsset mesh; };

    // A node of the glTF scene that is not a bone. Transforms are local, in metres, rotation in degrees (Godot's YXZ).
    struct GltfNode{
        std::string name;
        int parent = -1;
        Vec3 position{}, rotation{}, scale{1, 1, 1};
        // GltfModel::parts drawn by this node; skinned ones belong to the skin's Skeleton3D instead
        std::vector<int> parts;
        // a child of a bone (a sword in a hand): that skin and bone, the transform relative to it
        int skin = -1, bone = -1;
    };

    struct GltfModel{
        std::vector<GltfNode> nodes;
        std::vector<GltfPart> parts;
        std::vector<GltfMaterial> materials;
        std::vector<GltfImage> images;
        // one per skin, with every animation that moves its bones; each Skeleton3D hangs from that node (-1: the model's root)
        std::vector<SkeletonAsset> skeletons;
        std::vector<int> skeletonParents;
        // the animations of nodes that are not bones (a propeller, a door): channels with `bone` = index in `nodes`
        std::vector<SkeletalClip> nodeClips;
    };

    // `file` is the .glb, or the .gltf text. `load` reads a file named by a uri, relative to the model's folder.
    bool importGltf(const std::vector<uint8_t>& file, const std::function<bool(const std::string& uri, std::vector<uint8_t>& out)>& load,
                    const GltfImportOptions& options, GltfModel& out, std::string& error);

}
