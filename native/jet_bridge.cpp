#include "jet_bridge.hpp"
#include "gltf_import.hpp"
#include "physics.hpp"
#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/utility_functions.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

using namespace godot;
namespace{
    using jetstudio::NodeType;

    std::string utf8(const String& s){ const CharString c = s.utf8(); return std::string(c.get_data(), size_t(c.length())); }
    String gd(std::string_view s){ return String::utf8(s.data(), int64_t(s.size())); }

    bool number(const Variant& v){ return v.get_type() == Variant::FLOAT || v.get_type() == Variant::INT; }
    bool vec(const Dictionary& d, const char* key, jetstudio::Vec3& out){
        //keep the default
        if(!d.has(key)) return true;

        const Variant value = d[key];

        if(value.get_type() == Variant::VECTOR3){ const godot::Vector3 v = value; out = {float(v.x), float(v.y), float(v.z)}; return true; }

        if(value.get_type() == Variant::VECTOR2){ const godot::Vector2 v = value; out = {float(v.x), float(v.y), 0}; return true; }

        if(value.get_type() != Variant::ARRAY) return false;

        const Array a = value;

        if(a.size() < 2 || a.size() > 3 || !number(a[0]) || !number(a[1]) || (a.size() == 3 && !number(a[2]))) return false;

        out = {float(double(a[0])), float(double(a[1])), a.size() == 3 ? float(double(a[2])) : 0.0f};
        return true;
    }
    bool real(const Dictionary& d, const char* key, float& out){
        if(!d.has(key)) return true;

        if(!number(d[key])) return false;

        out = float(double(d[key]));
        return true;
    }
    bool integer(const Dictionary& d, const char* key, uint32_t& out, uint32_t max){
        if(!d.has(key)) return true;

        if(!number(d[key])) return false;

        const double value = d[key];

        if(value < 0 || value > max || value != double(int64_t(value))) return false;

        out = uint32_t(value);
        return true;
    }
    bool flag(const Dictionary& d, const char* key, bool& out){
        if(!d.has(key)) return true;

        if(d[key].get_type() != Variant::BOOL) return false;

        out = d[key];
        return true;
    }
    template <typename E> bool choice(const Dictionary& d, const char* key, E& out, std::initializer_list<const char*> names){
        if(!d.has(key)) return true;

        const String value = d[key];
        int i = 0;

        for(const char* name : names){ if(value == name){ out = E(i); return true; } ++i; }
        return false;
    }

    // The image as RGBA8, or null when Godot can not convert it (a compressed format it can not decode).
    Ref<Image> rgba8(const Ref<Image>& image){
        if(image->get_format() == Image::FORMAT_RGBA8) return image;

        Ref<Image> copy = image->duplicate();

        if(copy->is_compressed() && copy->decompress() != OK) return Ref<Image>();

        copy->convert(Image::FORMAT_RGBA8);

        if(copy->get_format() != Image::FORMAT_RGBA8 || copy->get_data().size() < int64_t(copy->get_width()) * copy->get_height() * 4)
            return Ref<Image>();

        return copy;
    }

    jetscript::Value toValue(const Variant& v, int depth = 0){
        switch(v.get_type()){
            case Variant::BOOL: return jetscript::Value(bool(v));
            case Variant::INT: return jetscript::Value(jetscript::Int(int64_t(v)));
            case Variant::FLOAT: return jetscript::Value(double(v));
            case Variant::STRING: case Variant::STRING_NAME: return jetscript::Value(utf8(v));
            case Variant::VECTOR3: { const godot::Vector3 x = v; return jetscript::Value(jetscript::Vector3{float(x.x), float(x.y), float(x.z)}); }
            case Variant::VECTOR2: { const godot::Vector2 x = v; return jetscript::Value(jetscript::Vector2{float(x.x), float(x.y)}); }
            case Variant::COLOR: { const godot::Color c = v; return jetscript::Value(jetscript::Color{c.r, c.g, c.b}); }
            case Variant::ARRAY:{
                auto out = jetscript::Value::newArray();

                if(depth > 0) return out;

                const Array a = v;

                for(int i = 0; i < a.size(); ++i) out.arrayPush(toValue(a[i], depth + 1));

                return out;
            }
            default: return {};
        }
    }
    // [x, y] vectors and 0xRRGGBB colours, as the scene stores them.
    jetscript::Value key_value(const Variant& v, const String& type){
        const Array a = v.get_type() == Variant::ARRAY ? Array(v) : Array();
        auto real = [&](int i){ return i < a.size() ? float(double(a[i])) : 0.0f; };

        if(type == "vector2") return jetscript::Value(jetscript::Vector2{real(0), real(1)});

        if(type == "vector3") return jetscript::Value(jetscript::Vector3{real(0), real(1), real(2)});

        if(type == "color" && (v.get_type() == Variant::INT || v.get_type() == Variant::FLOAT)){
            const uint32_t c = uint32_t(int64_t(v));
            return jetscript::Value(jetscript::Color{((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f});
        }

        if(type == "float" && (v.get_type() == Variant::INT || v.get_type() == Variant::FLOAT)) return jetscript::Value(double(v));

        if(type == "int" && (v.get_type() == Variant::INT || v.get_type() == Variant::FLOAT)) return jetscript::Value(jetscript::Int(int64_t(v)));

        return toValue(v);
    }

    // Standard base64 (padding optional); false on any other character.
    bool fromBase64(const String& text, std::vector<uint8_t>& out){
        const std::string in = utf8(text);
        uint32_t buffer = 0;
        int bits = 0;
        out.clear();
        out.reserve(in.size() * 3 / 4);

        for(char ch : in){
            int v;

            if(ch >= 'A' && ch <= 'Z') v = ch - 'A';
            else if(ch >= 'a' && ch <= 'z') v = ch - 'a' + 26;
            else if(ch >= '0' && ch <= '9') v = ch - '0' + 52;
            else if(ch == '+') v = 62;
            else if(ch == '/') v = 63;
            else if(ch == '=' || ch == '\n' || ch == '\r') continue;
            else return false;

            buffer = buffer << 6 | uint32_t(v);
            bits += 6;

            if(bits >= 8){
                bits -= 8;
                out.push_back(uint8_t(buffer >> bits));
            }
        }

        return true;
    }

    // A TileMapLayer's tiles as the scene stores them: tile_size [w, h]; tile_map_data, base64 of 6-byte little-endian records
    // (int16 x, int16 y, uint16 cell: atlas tile index | TRANSFORM_FLIP_H / _FLIP_V / _TRANSPOSE); tile_collision, one
    // digit per atlas tile (0 none, 1 solid, 2 one-way).
    bool readTiles(const Dictionary& node, jetstudio::NodeExtras& e){
        jetstudio::Vec3 size{16, 16, 0};

        if(!vec(node, "tile_size", size) || size.x < 1 || size.y < 1 || size.x > jetstudio::MaxTextureSide || size.y > jetstudio::MaxTextureSide)
            return false;

        e.tile_size[0] = uint16_t(size.x);
        e.tile_size[1] = uint16_t(size.y);
        const Variant data = node.get("tile_map_data", "");
        std::vector<uint8_t> bytes;

        if(data.get_type() != Variant::STRING || !fromBase64(data, bytes) || bytes.size() % 6) return false;

        struct Cell{ int x, y; uint16_t value; };
        std::vector<Cell> cells;
        int x0 = 0, y0 = 0, x1 = -1, y1 = -1;

        for(size_t i = 0; i + 6 <= bytes.size(); i += 6){
            const Cell c{int(int16_t(bytes[i] | bytes[i + 1] << 8)), int(int16_t(bytes[i + 2] | bytes[i + 3] << 8)),
                         uint16_t(bytes[i + 4] | bytes[i + 5] << 8)};

            if(c.value == jetstudio::EmptyCell) continue;

            if(c.value & 0x8000) return false;

            if(cells.empty()){ x0 = x1 = c.x; y0 = y1 = c.y; }

            x0 = std::min(x0, c.x); x1 = std::max(x1, c.x); y0 = std::min(y0, c.y); y1 = std::max(y1, c.y);
            cells.push_back(c);
        }

        if(!cells.empty()){
            const int w = x1 - x0 + 1, h = y1 - y0 + 1;

            if(w > jetstudio::MaxTileSide || h > jetstudio::MaxTileSide || w * h > jetstudio::MaxTileCells) return false;

            auto grid = std::make_shared<jetstudio::TileCells>(size_t(w) * size_t(h), jetstudio::EmptyCell);

            for(const auto& c : cells) (*grid)[size_t(c.y - y0) * size_t(w) + size_t(c.x - x0)] = c.value;

            e.cells = std::move(grid);
            e.cellsX = int16_t(x0);
            e.cellsY = int16_t(y0);
            e.cellsW = uint16_t(w);
            e.cellsH = uint16_t(h);
        }

        const Variant collision = node.get("tile_collision", "");

        if(collision.get_type() != Variant::STRING) return false;

        const std::string kinds = utf8(collision);

        if(kinds.size() > size_t(jetstudio::TileIndexMask) + 1) return false;

        e.tileCollision.clear();

        for(char k : kinds){
            if(k < '0' || k > '2') return false;

            e.tileCollision.push_back(uint8_t(k - '0'));
        }

        //trailing tiles without collision need no entry
        while(!e.tileCollision.empty() && e.tileCollision.back() == 0) e.tileCollision.pop_back();

        return flag(node, "collision_enabled", e.collision_enabled);
    }

    bool readAnimations(const Array& list, std::vector<jetstudio::Animation>& out){
        for(int i = 0; i < list.size(); ++i){
            if(list[i].get_type() != Variant::DICTIONARY) return false;

            const Dictionary entry = list[i];
            jetstudio::Animation a;
            a.name = utf8(entry.get("name", ""));
            a.length = float(double(entry.get("length", 1.0)));
            const String loop = entry.get("loop", "none");
            a.loop = loop == "linear" ? 1 : loop == "pingpong" ? 2 : 0;
            const Array tracks = entry.get("tracks", Array());

            for(int t = 0; t < tracks.size(); ++t){
                if(tracks[t].get_type() != Variant::DICTIONARY) return false;

                const Dictionary source = tracks[t];
                jetstudio::AnimationTrack track;
                track.path = utf8(source.get("path", "."));
                const bool method = bool(source.get("method", false));

                if(!method) track.property = utf8(source.get("property", ""));

                if(!method && track.property.empty()) continue;

                track.interpolation = String(source.get("interpolation", "linear")) == "nearest" ? 0 : 1;
                const String type = source.get("type", "");
                const Array keys = source.get("keys", Array());

                for(int k = 0; k < keys.size(); ++k){
                    if(keys[k].get_type() != Variant::DICTIONARY) return false;

                    const Dictionary key = keys[k];
                    jetstudio::AnimationKey outKey;
                    outKey.time = float(double(key.get("time", 0.0)));

                    //left behind by a shorter length, as in Godot
                    if(outKey.time > a.length) continue;

                    outKey.transition = float(double(key.get("transition", 1.0)));

                    if(method){
                        outKey.method = utf8(key.get("method", ""));
                        const Array args = key.get("args", Array());

                        for(int j = 0; j < args.size(); ++j) outKey.args.push_back(toValue(args[j]));
                    } else {
                        outKey.value = key_value(key.get("value", Variant()), type);
                    }

                    track.keys.push_back(std::move(outKey));
                }

                std::stable_sort(track.keys.begin(), track.keys.end(), [](const auto& x, const auto& y){ return x.time < y.time; });
                a.tracks.push_back(std::move(track));
            }

            out.push_back(std::move(a));
        }

        return true;
    }

    Variant toVariant(const jetscript::Value& v, int depth = 0){
        using jetscript::Type;

        switch(v.type()){
            case Type::Bool: return v.asBool();
            case Type::Int: return int64_t(v.asInt());
            case Type::Float: return double(v.asReal());
            case Type::String: return gd(v.asString());
            case Type::Vector3: { const auto x = v.asVector3(); return godot::Vector3(x.x, x.y, x.z); }
            case Type::Vector2: { const auto x = v.asVector2(); return godot::Vector2(x.x, x.y); }
            case Type::Color: { const auto c = v.asColor(); return godot::Color(c.r, c.g, c.b); }
            case Type::Array:{
                Array a;

                if(depth < 4) for(size_t i = 0; i < v.arraySize(); ++i) a.push_back(toVariant(v.arrayGet(i), depth + 1));

                return a;
            }
            default: return Variant();
        }
    }

    // An imported clip for the editor: name, length and channels (bone or node, kind, key times; node clips also the values).
    Dictionary clipInfo(const jetstudio::SkeletalClip& clip, bool bones){
        Dictionary out;
        Array channels;

        for(const auto& ch : clip.channels){
            Dictionary channel;
            channel["target"] = ch.bone; channel["kind"] = ch.kind; channel["step"] = ch.step;
            PackedFloat32Array times, values;

            for(float t : ch.times) times.push_back(t);

            if(!bones) for(float v : ch.values) values.push_back(v);

            channel["times"] = times;

            if(!bones) channel["values"] = values;

            channels.push_back(channel);
        }

        out["name"] = gd(clip.name); out["length"] = clip.length; out["channels"] = channels;
        return out;
    }

    bool gltfOptions(const Dictionary& options, jetstudio::GltfImportOptions& out){
        return real(options, "scale", out.scale) && flag(options, "generate_lods", out.generate_lods) && integer(options, "reduce", out.reduce, 100);
    }

    // A .glb or .gltf from the editor: its bytes, and the files it names (.bin buffers), read by the editor: {uri: bytes}.
    bool loadGltf(const PackedByteArray& bytes, const Dictionary& files, const jetstudio::GltfImportOptions& options, jetstudio::GltfModel& model,
                  std::string& error){
        const std::vector<uint8_t> file(bytes.ptr(), bytes.ptr() + bytes.size());
        auto load = [&](const std::string& uri, std::vector<uint8_t>& out){
            if(files.get(gd(uri), Variant()).get_type() != Variant::PACKED_BYTE_ARRAY) return false;

            const PackedByteArray data = files[gd(uri)];
            out.assign(data.ptr(), data.ptr() + data.size());
            return !out.empty();
        };
        return jetstudio::importGltf(file, load, options, model, error);
    }

    bool importOptions(const Dictionary& options, jetstudio::ObjImportOptions& out){
        return real(options, "scale", out.scale) && flag(options, "mirror_x", out.mirror_x) && flag(options, "flip_faces", out.flip_faces)
            && flag(options, "flip_v", out.flip_v) && flag(options, "generate_lods", out.generate_lods)
            && integer(options, "reduce", out.reduce, 100);
    }

    struct Flattener{
        jetstudio::Description d;
        const Dictionary& sources;
        String error;
        Dictionary images, models;
        std::unordered_map<std::string, JetBridge::CachedTexture>* textures = nullptr;
        std::unordered_map<std::string, JetBridge::CachedModel>* parsed = nullptr;
        // Texture index for a res:// path; -1 for none, -2 on error.
        int textureIndex(const String& path){
            if(path.is_empty()) return -1;

            const std::string p = utf8(path);

            for(size_t i = 0; i < d.textures.size(); ++i) if(d.textures[i].path == p) return int(i);

            Variant value = images.get(path, Variant());
            int mode = 0;
            uint32_t paletteFps = 0;

            if(value.get_type() == Variant::DICTIONARY){
                const Dictionary entry = value;

                if(!choice(entry, "palette", mode, {"Auto", "Quantize", "RGB565"}) || !integer(entry, "palette_fps", paletteFps, 127)){
                    error = "Invalid import options: " + path;
                    return -2;
                }

                value = entry.get("image", Variant());
            }

            const Ref<Image> image = value;
            //a missing image renders untextured; the editor reports it and refuses exports.
            if(image.is_null() || image->is_empty()) return -1;

            auto& entry = (*textures)[p];

            if(entry.image != image->get_instance_id() || entry.mode != mode || entry.paletteFps != paletteFps){
                const Ref<Image> rgba = rgba8(image);

                if(rgba.is_null()){
                    textures->erase(p);
                    error = "Can not convert the image to RGBA: " + path;
                    return -2;
                }

                const PackedByteArray bytes = rgba->get_data();
                std::string message;

                if(!jetstudio::makeTexture(p, rgba->get_width(), rgba->get_height(), bytes.ptr(), entry.asset, message,
                                             jetstudio::PaletteMode(mode), uint8_t(paletteFps))){
                    textures->erase(p);
                    error = gd(message);
                    return -2;
                }

                entry.image = image->get_instance_id();
                entry.mode = mode;
                entry.paletteFps = paletteFps;
            }

            d.textures.push_back(entry.asset);
            return int(d.textures.size()) - 1;
        }
        // Mesh index for a part of an imported model; -1 when absent (draws nothing), -2 on error.
        int meshIndex(const String& path, const String& part){
            if(path.is_empty()) return -1;

            const std::string key = utf8(path) + "#" + utf8(part);

            for(size_t i = 0; i < d.meshes.size(); ++i) if(d.meshes[i].path == key) return int(i);

            if(models.get(path, Variant()).get_type() != Variant::DICTIONARY) return -1;

            const JetBridge::CachedModel* entry = model(path);

            if(!entry) return -2;

            for(const auto& p : entry->parts){
                if(gd(p.name) != part) continue;

                if(d.meshes.size() >= jetstudio::MaxMeshAssets){ error = "At most 128 models per scene."; return -2; }
                d.meshes.push_back(p.mesh);
                d.meshes.back().path = key;
                return int(d.meshes.size()) - 1;
            }

            return -1;
        }
        // Skeleton index for "res://model.glb#skin0" (a Skeleton3D's skeleton, an AnimationPlayer's library); -1 for none, -2 on error.
        int skeletonIndex(const String& reference){
            if(reference.is_empty()) return -1;

            for(size_t i = 0; i < d.skeletons.size(); ++i) if(d.skeletons[i].path == utf8(reference)) return int(i);

            const int hash = reference.rfind("#skin");
            const JetBridge::CachedModel* entry = hash > 0 ? model(reference.substr(0, hash)) : nullptr;
            const int64_t skin = hash > 0 ? reference.substr(hash + 5).to_int() : -1;

            if(!entry || skin < 0 || skin >= int64_t(entry->skeletons.size())){
                if(error.is_empty()) error = "Missing skeleton: " + reference;

                return -2;
            }

            if(d.skeletons.size() >= jetstudio::MaxSkeletons){ error = "At most 16 skeletons per scene."; return -2; }

            d.skeletons.push_back(entry->skeletons[size_t(skin)]);
            d.skeletons.back().path = utf8(reference);
            return int(d.skeletons.size()) - 1;
        }
        // An imported model, parsed once per version of the file and its import options; null on error.
        const JetBridge::CachedModel* model(const String& path){
            if(models.get(path, Variant()).get_type() != Variant::DICTIONARY) return nullptr;

            const Dictionary model = models[path];
            auto& entry = (*parsed)[utf8(path)];

            if(model.has("gltf")){
                const PackedByteArray bytes = model["gltf"];
                const Dictionary options = model.get("options", Dictionary());
                const int64_t stamp[3] = {int64_t(bytes.size()), int64_t(String(model.get("stamp", "")).hash()), int64_t(options.hash())};

                if(!std::equal(stamp, stamp + 3, entry.stamp) || entry.parts.empty()){
                    jetstudio::GltfImportOptions o;
                    jetstudio::GltfModel gltf;
                    std::string message;

                    if(!gltfOptions(options, o)){ parsed->erase(utf8(path)); error = "Invalid import options: " + path; return nullptr; }

                    if(!loadGltf(bytes, model.get("files", Dictionary()), o, gltf, message)){
                        parsed->erase(utf8(path));
                        error = path + String(": ") + gd(message);
                        return nullptr;
                    }

                    entry.parts.clear();

                    for(auto& part : gltf.parts) entry.parts.push_back({part.name, "", "", std::move(part.mesh)});

                    entry.skeletons = std::move(gltf.skeletons);
                    std::copy(stamp, stamp + 3, entry.stamp);
                }

                return &entry;
            }

            const String obj = model.get("obj", ""), mtl = model.get("mtl", "");
            const Dictionary options = model.get("options", Dictionary());
            const int64_t stamp[3] = {int64_t(obj.hash()) << 20 ^ obj.length(), int64_t(mtl.hash()), int64_t(options.hash())};

            if(!std::equal(stamp, stamp + 3, entry.stamp) || entry.parts.empty()){
                jetstudio::ObjImportOptions o;
                std::vector<jetstudio::ObjMaterial> materials;
                std::string message;

                if(!importOptions(options, o)){ parsed->erase(utf8(path)); error = "Invalid import options: " + path; return nullptr; }

                if(!jetstudio::importObj(utf8(obj), utf8(mtl), o, entry.parts, materials, message)){
                    parsed->erase(utf8(path));
                    error = path + String(": ") + gd(message);
                    return nullptr;
                }

                std::copy(stamp, stamp + 3, entry.stamp);
            }

            return &entry;
        }
        int scriptIndex(const String& path){
            const std::string p = utf8(path);

            for(size_t i = 0; i < d.scripts.size(); ++i) if(d.scripts[i].path == p) return int(i);

            if(!sources.has(path)){ error = "Script not found: " + path; return -1; }
            d.scripts.push_back({p, utf8(sources[path])});
            return int(d.scripts.size()) - 1;
        }
        // Iterative on purpose, so a deep scene tree can not blow the native stack.
        bool run(const Dictionary& root){
            std::vector<std::pair<Dictionary, int32_t>> stack{{root, -1}};

            while(!stack.empty()){
                const Dictionary node = stack.back().first;
                const int32_t parent = stack.back().second;
                stack.pop_back();

                if(d.nodes.size() >= jetstudio::MaxNodes){ error = "At most 256 nodes per scene."; return false; }
                jetstudio::NodeDesc n;
                n.parent = parent;

                if(!number(node.get("id", Variant())) || node.get("name", Variant()).get_type() != Variant::STRING){
                    error = "Node without id or name."; return false;
                }

                n.id = uint32_t(int64_t(node["id"]));
                n.name = utf8(node["name"]);

                if(!choice(node, "type", n.type, {"Node", "Node3D", "MeshInstance3D", "Camera3D", "DirectionalLight3D", "WorldEnvironment",
                                                   "Label", "TextureRect", "ColorRect", "StaticBody3D", "CharacterBody3D",
                                                   "RigidBody3D", "Area3D", "CollisionShape3D", "CPUParticles3D", "Sprite3D", "Control",
                                                   "Node2D", "Sprite2D", "AnimatedSprite2D", "Camera2D", "StaticBody2D", "CharacterBody2D",
                                                   "RigidBody2D", "Area2D", "CollisionShape2D", "Timer", "AnimationPlayer",
                                                   "Skeleton3D", "BoneAttachment3D", "TileMapLayer"})){
                    error = "Unsupported node type: " + String(node["type"]); return false;
                }

                jetstudio::Vec3 uv_scale{n.uv_scale[0], n.uv_scale[1], 1}, uv_offset{};
                uint32_t shininess = n.shininess;
                int filter = n.bilinear ? 1 : 0;
                bool ok = vec(node, "position", n.position) && vec(node, "rotation", n.rotation) && vec(node, "scale", n.scale)
                    && flag(node, "visible", n.visible)
                    && choice(node, "mesh", n.shape, {"Box", "Sphere", "Plane", "Pyramid", "Cylinder", "Capsule", "Quad", "Torus", "File"})
                    && integer(node, "color", n.color, 0xffffff)
                    && choice(node, "shading", n.shading, {"Gouraud", "Flat", "Unlit", "Phong", "Additive", "Water", "Subtract", "Multiply"})
                    && vec(node, "uv_scale", uv_scale) && vec(node, "uv_offset", uv_offset)
                    && choice(node, "texture_filter", filter, {"Nearest", "Linear"})
                    && flag(node, "texture_repeat", n.repeat) && flag(node, "perspective_correct", n.perspective)
                    && choice(node, "texture_border", n.black_border, {"Clamp", "Black"})
                    && real(node, "alpha", n.alpha) && real(node, "specular", n.specular) && integer(node, "shininess", shininess, 255)
                    && choice(node, "cull_mode", n.cull, {"Back", "Front", "Disabled"}) && flag(node, "billboard", n.billboard)
                    && choice(node, "draw_order", n.draw_order, {"Default", "Background", "On Top"})
                    && real(node, "diffuse", n.diffuse) && flag(node, "reflection", n.reflection)
                    && flag(node, "water_far_edge", n.water_far_edge)
                    && flag(node, "water_mirror_at_point", n.extras().water_at_point) && vec(node, "water_mirror_point", n.extras().water_point)
                    && choice(node, "blend_mode", n.blend_mode, {"Mix", "Add", "Subtract", "Multiply"})
                    && vec(node, "size", n.extras().size)
                    && choice(node, "background_mode", n.extras().background_mode, {"Color", "Gradient", "Panorama"})
                    && integer(node, "sky_top_color", n.extras().skyTop, 0xffffff) && integer(node, "sky_horizon_color", n.extras().skyHorizon, 0xffffff)
                    && integer(node, "ground_horizon_color", n.extras().groundHorizon, 0xffffff)
                    && integer(node, "ground_bottom_color", n.extras().groundBottom, 0xffffff)
                    && real(node, "fov", n.extras().fov) && real(node, "near", n.extras().near) && real(node, "far", n.extras().far) && flag(node, "current", n.extras().current)
                    && integer(node, "light_color", n.extras().light_color, 0xffffff) && real(node, "light_energy", n.extras().energy)
                    && flag(node, "lens_flare", n.extras().lens_flare)
                    && integer(node, "background_color", n.extras().background, 0xffffff) && integer(node, "ambient_color", n.extras().ambient, 0xffffff)
                    && flag(node, "fog_enabled", n.extras().fog_enabled) && real(node, "fog_depth_begin", n.extras().fog_begin)
                    && real(node, "fog_depth_end", n.extras().fog_end);
                //post-processing: CRT intensity 0..1 in the scene, cel shading bands 4..32 (low lighting bits dropped 6..3)
                float crtIntensity = n.more().crt_intensity / 255.0f;
                int bands = 6 - n.more().cel_bits;
                ok = ok && flag(node, "crt_scanlines", n.extras().crt) && real(node, "crt_intensity", crtIntensity)
                    && flag(node, "cel_shading", n.extras().cel_shading) && choice(node, "cel_shading_bands", bands, {"4", "8", "16", "32"})
                    && flag(node, "fxaa", n.extras().fxaa) && flag(node, "bloom", n.extras().bloom) && flag(node, "pixelate", n.extras().pixelate)
                    && flag(node, "chromatic_aberration", n.extras().chromatic) && flag(node, "motion_blur", n.extras().motion_blur);
                n.extras().crt_intensity = uint8_t(std::clamp(std::round(crtIntensity * 255), 0.0f, 255.0f));
                n.extras().cel_bits = uint8_t(6 - bands);
                //GeometryInstance3D visibility range, metres in the scene and cm in the runtime
                float range[4] = {0, 0, 0, 0};
                ok = ok && real(node, "visibility_range_begin", range[0]) && real(node, "visibility_range_begin_margin", range[1])
                    && real(node, "visibility_range_end", range[2]) && real(node, "visibility_range_end_margin", range[3])
                    && choice(node, "visibility_range_fade_mode", n.visibility_fade, {"Disabled", "Self"});
                uint16_t* cm[] = {&n.visibility_begin, &n.visibility_begin_margin, &n.visibility_end, &n.visibility_end_margin};

                for(int i = 0; i < 4; ++i) *cm[i] = uint16_t(std::clamp(std::round(range[i] * 100), 0.0f, 65535.0f));
                //lod_bias, in tenths in the runtime
                float lodBias = n.lod_bias / 10.0f;
                ok = ok && real(node, "lod_bias", lodBias);
                n.lod_bias = uint8_t(std::clamp(std::round(lodBias * 10), 1.0f, 255.0f));
                //physics bodies and shapes; 2D ones have Godot's 2D shape names and one angular velocity.
                const bool flat = jetstudio::physics::isFlat(n.type);
                uint32_t layer = n.more().collision_layer, mask = n.more().collision_mask;
                ok = ok && (flat ? choice(node, "shape", n.extras().collision, {"Rectangle", "Circle", "Capsule"})
                                 : choice(node, "shape", n.extras().collision, {"Box", "Sphere", "Capsule"}))
                    && flag(node, "one_way_collision", n.extras().oneWay) && real(node, "radius", n.extras().radius)
                    && real(node, "height", n.extras().height) && flag(node, "disabled", n.extras().disabled)
                    && integer(node, "collision_layer", layer, 0xffffffffu) && integer(node, "collision_mask", mask, 0xffffffffu)
                    && real(node, "mass", n.extras().mass) && real(node, "gravity_scale", n.extras().gravity_scale) && real(node, "linear_damp", n.extras().linear_damp)
                    && real(node, "angular_damp", n.extras().angular_damp) && real(node, "friction", n.extras().friction) && real(node, "bounce", n.extras().bounce)
                    && vec(node, "linear_velocity", n.extras().linear_velocity)
                    && (flat ? real(node, "angular_velocity", n.extras().angular_velocity.z) : vec(node, "angular_velocity", n.extras().angular_velocity))
                    && flag(node, "freeze", n.extras().freeze) && real(node, "floor_max_angle", n.extras().floor_max_angle) && flag(node, "monitoring", n.extras().monitoring);
                n.extras().collision_layer = layer;
                n.extras().collision_mask = mask;
                //CPUParticles3D, same property names as Godot.
                uint32_t amount = n.more().amount;
                ok = ok && flag(node, "emitting", n.extras().emitting) && flag(node, "one_shot", n.extras().one_shot) && flag(node, "additive", n.extras().additive)
                    && flag(node, "no_depth_test", n.extras().no_depth_test)
                    && integer(node, "amount", amount, jetstudio::MaxParticles) && real(node, "lifetime", n.extras().lifetime)
                    && real(node, "lifetime_randomness", n.extras().lifetime_randomness) && real(node, "explosiveness", n.extras().explosiveness)
                    && vec(node, "direction", n.extras().direction) && real(node, "spread", n.extras().spread) && vec(node, "gravity", n.extras().gravity)
                    && real(node, "initial_velocity_min", n.extras().velocityMin) && real(node, "initial_velocity_max", n.extras().velocityMax)
                    && real(node, "damping_min", n.extras().damping_min) && real(node, "damping_max", n.extras().damping_max)
                    && choice(node, "particle_style", n.extras().particle_style, {"Sparks", "Water", "Puff"})
                    && integer(node, "color_end", n.extras().color_end, 0xffffff) && real(node, "puff_size", n.extras().puff_size)
                    && real(node, "puff_size_end", n.extras().puff_size_end)
                    && choice(node, "emission_shape", n.extras().emission_shape, {"Point", "Sphere", "Box"})
                    && real(node, "emission_sphere_radius", n.extras().emissionRadius) && vec(node, "emission_box_extents", n.extras().emissionBox);
                n.extras().amount = uint16_t(amount);

                if(n.type == NodeType::AnimationPlayer){
                    if(node.has("autoplay")) n.extras().animation = utf8(node["autoplay"]);

                    ok = ok && real(node, "speed_scale", n.extras().speed_scale)
                        && real(node, "playback_default_blend_time", n.extras().default_blend)
                        && readAnimations(node.get("animations", Array()), n.extras().playerAnimations);
                }

                //timer: wait_time and autostart are kept in lifetime and autoplay; Godot does not autostart by default.
                if(n.type == NodeType::Timer){
                    n.extras().autoplay = false;
                    ok = ok && real(node, "wait_time", n.extras().lifetime) && flag(node, "autostart", n.extras().autoplay);
                }

                //"size" is in pixels on Controls; on a collision shape it is the box (rectangle) size.
                if(jetstudio::physics::isCollisionShape(n.type)){
                    n.extras().boxSize = n.extras().size;
                    n.extras().size = jetstudio::NodeDesc{}.extras().size;
                }

                //Sprite3D, Godot's names; modulate is the colour that tints the texture.
                uint32_t hframes = n.hframes, vframes = n.vframes, frame = n.frame;
                ok = ok && integer(node, "hframes", hframes, 256) && integer(node, "vframes", vframes, 256) && integer(node, "frame", frame, 65535)
                    && flag(node, "flip_h", n.flip_h) && flag(node, "flip_v", n.flip_v) && real(node, "pixel_size", n.pixel_size)
                    && flag(node, "mirror_h", n.mirror_h) && flag(node, "mirror_v", n.mirror_v);
                n.hframes = uint16_t(std::max<uint32_t>(1, hframes));
                n.vframes = uint16_t(std::max<uint32_t>(1, vframes));
                n.frame = uint16_t(frame);

                if(n.type == NodeType::Sprite3D || jetstudio::isNode2d(n.type)){
                    //Godot's default modulate: the texture as it is
                    n.color = 0xffffff;
                    ok = ok && integer(node, "modulate", n.color, 0xffffff);
                }

                if(jetstudio::isNode2d(n.type)){
                    //2D: one rotation in degrees, clockwise; z_index may be negative.
                    ok = ok && real(node, "rotation_degrees", n.rotation.z) && flag(node, "centered", n.centered);

                    if(!node.has("scale")) n.scale = {1, 1, 1};

                    jetstudio::Vec3 offset{}, zoom{1, 1, 0};
                    ok = ok && vec(node, "offset", offset) && vec(node, "zoom", zoom) && flag(node, "enabled", n.extras().current);
                    n.offset[0] = offset.x;
                    n.offset[1] = offset.y;
                    n.extras().zoom[0] = zoom.x;
                    n.extras().zoom[1] = zoom.y;

                    if(node.has("z_index")){
                        if(!number(node["z_index"])) ok = false;
                        else n.z_index = int16_t(std::clamp(int64_t(node["z_index"]), int64_t(-4096), int64_t(4096)));
                    }

                    //Godot's default
                    if(n.type == NodeType::Camera2D && !node.has("enabled")) n.extras().current = true;

                    ok = ok && flag(node, "autoplay", n.extras().autoplay) && real(node, "speed_scale", n.extras().speed_scale);

                    for(const char* key : {"animations", "animation"}){
                        if(!node.has(key)) continue;

                        if(node[key].get_type() != Variant::STRING) ok = false;
                        else (std::string_view(key) == "animations" ? n.extras().animations : n.extras().animation) = utf8(node[key]);
                    }
                }

                uint32_t segments = n.segments, text_scale = n.more().text_scale, subdivide[2] = {0, 0};
                ok = ok && integer(node, "segments", segments, 64) && integer(node, "text_scale", text_scale, 8)
                    && integer(node, "subdivide_width", subdivide[0], 63) && integer(node, "subdivide_depth", subdivide[1], 63);
                n.segments = uint16_t(segments);
                n.extras().text_scale = uint8_t(text_scale);
                n.extras().subdivide[0] = uint8_t(subdivide[0]);
                n.extras().subdivide[1] = uint8_t(subdivide[1]);

                if(node.has("text")){
                    if(node["text"].get_type() != Variant::STRING) ok = false;
                    else n.extras().text = utf8(node["text"]);
                }

                if(!ok){ error = "Invalid property in node " + String(node["name"]) + "."; return false; }
                n.uv_scale[0] = uv_scale.x; n.uv_scale[1] = uv_scale.y; n.uv_offset[0] = uv_offset.x; n.uv_offset[1] = uv_offset.y;
                n.shininess = uint8_t(shininess);
                n.bilinear = filter == 1;

                if(n.type == NodeType::MeshInstance3D) n.texture = textureIndex(node.get("albedo_texture", ""));

                if(n.type == NodeType::TextureRect || n.type == NodeType::Sprite3D || n.type == NodeType::Sprite2D
                    || n.type == NodeType::AnimatedSprite2D || n.type == NodeType::TileMapLayer)
                    n.texture = textureIndex(node.get("texture", ""));

                if(n.type == NodeType::TileMapLayer && !readTiles(node, n.extras())){
                    error = "Invalid tiles in TileMapLayer " + String(node["name"]) + "."; return false;
                }

                if(n.type == NodeType::WorldEnvironment) n.extras().sky_texture = textureIndex(node.get("sky_texture", ""));

                if(n.type == NodeType::MeshInstance3D && n.shape == jetstudio::Shape::Mesh)
                    n.mesh = meshIndex(node.get("mesh_file", ""), node.get("mesh_part", ""));

                //imported glTF: a Skeleton3D's model skin, a BoneAttachment3D's bone, an AnimationPlayer's clips
                if(n.type == NodeType::Skeleton3D){
                    const int skeleton = skeletonIndex(node.get("skeleton", ""));

                    if(skeleton == -2) return false;

                    n.extras().skeleton = int16_t(skeleton);
                }

                if(n.type == NodeType::BoneAttachment3D) n.extras().bone_name = utf8(String(node.get("bone_name", "")));

                //the library's clips join the player's own animations, each looping as the Animation panel set it
                if(n.type == NodeType::AnimationPlayer && !String(node.get("library", "")).is_empty()){
                    const int skeleton = skeletonIndex(node.get("library", ""));

                    if(skeleton == -2) return false;

                    n.extras().library = utf8(String(node.get("library", "")));
                    const Dictionary loops = node.get("library_loops", Dictionary());
                    auto& animations = n.extras().playerAnimations;
                    const auto& clips = d.skeletons[size_t(skeleton)].clips;

                    for(size_t c = 0; c < clips.size() && animations.size() < jetstudio::MaxAnimations; ++c){
                        bool own = false;

                        for(const auto& a : animations) own = own || a.name == clips[c].name;

                        if(own) continue;

                        jetstudio::Animation a;
                        const String loop = loops.get(String::utf8(clips[c].name.c_str()), "linear");
                        a.name = clips[c].name;
                        a.length = std::max(clips[c].length, 0.001f);
                        a.loop = loop == "pingpong" ? 2 : loop == "none" ? 0 : 1;
                        a.skeleton = int16_t(skeleton);
                        a.clip = int16_t(c);
                        animations.push_back(std::move(a));
                    }
                }

                if(n.texture == -2 || n.more().sky_texture == -2 || n.mesh == -2) return false;

                const String script = node.get("script", "");

                if(!script.is_empty()){
                    n.script = scriptIndex(script);

                    if(n.script < 0) return false;

                    const Dictionary overrides = node.get("script_properties", Dictionary());
                    const Array keys = overrides.keys();

                    for(int i = 0; i < keys.size(); ++i)
                        n.overrides.push_back({utf8(keys[i]), toValue(overrides[keys[i]])});
                }

                const int32_t index = int32_t(d.nodes.size());
                d.nodes.push_back(std::move(n));
                const Array children = node.get("children", Array());

                for(int i = children.size() - 1; i >= 0; --i){
                    if(children[i].get_type() != Variant::DICTIONARY){ error = "Invalid child."; return false; }
                    stack.push_back({children[i], index});
                }
            }

            return true;
        }
    };

    Array diagnostics(const std::vector<jetscript::Diagnostic>& list){
        Array out;

        for(const auto& e : list){
            Dictionary item;
            item["line"] = e.line; item["column"] = e.column; item["message"] = gd(e.message);
            out.push_back(item);
        }

        return out;
    }
}

void JetBridge::_bind_methods(){
    ClassDB::bind_method(D_METHOD("load_scene", "document", "scripts", "assets"), &JetBridge::load_scene);
    ClassDB::bind_method(D_METHOD("import_model", "obj", "mtl", "options"), &JetBridge::import_model);
    ClassDB::bind_method(D_METHOD("import_gltf", "file", "files", "options"), &JetBridge::import_gltf);
    ClassDB::bind_method(D_METHOD("texture_info", "image", "palette"), &JetBridge::texture_info);
    ClassDB::bind_method(D_METHOD("set_editor_camera", "position", "rotation", "fov"), &JetBridge::set_editor_camera);
    ClassDB::bind_method(D_METHOD("use_editor_camera", "enabled"), &JetBridge::use_editor_camera);
    ClassDB::bind_method(D_METHOD("set_wireframe", "enabled"), &JetBridge::set_wireframe);
    ClassDB::bind_method(D_METHOD("set_editor_canvas", "enabled", "zoom", "origin"), &JetBridge::set_editor_canvas);
    ClassDB::bind_method(D_METHOD("preview_animation", "player", "name", "time"), &JetBridge::preview_animation);
    ClassDB::bind_method(D_METHOD("update", "delta"), &JetBridge::update);
    ClassDB::bind_method(D_METHOD("render_frame"), &JetBridge::render_frame);
    ClassDB::bind_method(D_METHOD("play_start"), &JetBridge::play_start);
    ClassDB::bind_method(D_METHOD("play_stop"), &JetBridge::play_stop);
    ClassDB::bind_method(D_METHOD("is_playing"), &JetBridge::is_playing);
    ClassDB::bind_method(D_METHOD("set_input", "mask"), &JetBridge::set_input);
    ClassDB::bind_method(D_METHOD("take_log"), &JetBridge::take_log);
    ClassDB::bind_method(D_METHOD("pick", "x", "y"), &JetBridge::pick);
    ClassDB::bind_method(D_METHOD("floor_drop", "id"), &JetBridge::floor_drop);
    ClassDB::bind_method(D_METHOD("drawn_rect", "id"), &JetBridge::drawn_rect);
    ClassDB::bind_method(D_METHOD("memory_estimate", "textures_in_place"), &JetBridge::memory_estimate);
    ClassDB::bind_method(D_METHOD("shape_outline", "id"), &JetBridge::shape_outline);
    ClassDB::bind_method(D_METHOD("compile_script", "source", "path"), &JetBridge::compile_script);
    ClassDB::bind_method(D_METHOD("class_db"), &JetBridge::class_db);
    ClassDB::bind_method(D_METHOD("node_state", "id"), &JetBridge::node_state);
    ClassDB::bind_method(D_METHOD("statistics"), &JetBridge::statistics);
    ClassDB::bind_method(D_METHOD("export_pack"), &JetBridge::export_pack);
    ClassDB::bind_method(D_METHOD("set_resolution", "width", "height"), &JetBridge::set_resolution);
    ClassDB::bind_method(D_METHOD("set_input_map", "actions"), &JetBridge::set_input_map);
    ClassDB::bind_method(D_METHOD("set_scenes", "path", "others"), &JetBridge::set_scenes);
    ClassDB::bind_method(D_METHOD("set_autoloads", "autoloads"), &JetBridge::set_autoloads);
    ClassDB::bind_method(D_METHOD("frame_bytes"), &JetBridge::frame_bytes);
}

JetBridge::JetBridge(){ rgb_.resize(jetstudio::DefaultWidth * jetstudio::DefaultHeight * 3); }

// The document's signal connections ({from, signal, to, method, flags} by node id) by index in the flattened nodes.
// Ones whose nodes are gone are left out.
static std::vector<jetstudio::SceneConnection> connectionsOf(const Dictionary& document, const std::vector<jetstudio::NodeDesc>& nodes){
    std::unordered_map<uint32_t, int32_t> index;

    for(size_t i = 0; i < nodes.size(); ++i) index[nodes[i].id] = int32_t(i);

    std::vector<jetstudio::SceneConnection> out;
    const Array list = document.get("connections", Array());

    for(int i = 0; i < list.size(); ++i){
        if(list[i].get_type() != Variant::DICTIONARY) continue;

        const Dictionary entry = list[i];
        const auto from = index.find(uint32_t(int64_t(entry.get("from", 0)))), to = index.find(uint32_t(int64_t(entry.get("to", 0))));

        if(from == index.end() || to == index.end()) continue;

        jetstudio::SceneConnection c;
        c.from = from->second;
        c.to = to->second;
        c.signal = utf8(entry.get("signal", ""));
        c.method = utf8(entry.get("method", ""));
        c.flags = uint32_t(int64_t(entry.get("flags", 0))) & 4u;
        out.push_back(std::move(c));
    }

    return out;
}

String JetBridge::load_scene(const Dictionary& document, const Dictionary& scripts, const Dictionary& assets){
    if(int(document.get("version", 0)) != 2 || document.get("root", Variant()).get_type() != Variant::DICTIONARY)
        return "Invalid scene document (expected jetscene version 2).";
    Flattener flat{{}, scripts, {}};
    flat.images = assets.get("textures", Dictionary());
    flat.models = assets.get("models", Dictionary());
    flat.textures = &textureCache_;
    flat.parsed = &modelCache_;

    //assets renamed or deleted during the session would keep their converted copies for ever
    for(auto it = textureCache_.begin(); it != textureCache_.end();) it = flat.images.has(gd(it->first)) ? std::next(it) : textureCache_.erase(it);

    for(auto it = modelCache_.begin(); it != modelCache_.end();) it = flat.models.has(gd(it->first)) ? std::next(it) : modelCache_.erase(it);

    if(!flat.run(document["root"])) return flat.error;

    flat.d.name = flat.d.nodes.front().name;
    flat.d.path = utf8(scenePath_);
    std::vector<jetstudio::SceneConnection> mainConnections = connectionsOf(document, flat.d.nodes);
    std::vector<jetstudio::NodeDesc> main = std::move(flat.d.nodes);
    const Array paths = otherScenes_.keys();

    for(int i = 0; i < paths.size(); ++i){
        const Dictionary other = otherScenes_[paths[i]];

        if(int(other.get("version", 0)) != 2 || other.get("root", Variant()).get_type() != Variant::DICTIONARY)
            return "Invalid scene document: " + String(paths[i]);
        flat.d.nodes.clear();

        if(!flat.run(other["root"])) return flat.error + " (" + String(paths[i]) + ")";

        std::vector<jetstudio::SceneConnection> links = connectionsOf(other, flat.d.nodes);
        flat.d.scenes.push_back({utf8(paths[i]), std::move(flat.d.nodes), std::move(links)});
    }

    flat.d.nodes = std::move(main);
    flat.d.connections = std::move(mainConnections);

    for(int i = 0; i < autoloads_.size(); ++i){
        const Dictionary entry = autoloads_[i];
        const int script = flat.scriptIndex(entry.get("path", ""));

        if(script < 0) return flat.error;

        flat.d.autoloads.push_back({utf8(entry.get("name", "")), script});
    }

    flat.d.width = width_;
    flat.d.height = height_;
    flat.d.actions = actions_;
    std::string error;

    if(!runtime_.load(flat.d, error)) return gd(error);

    return "";
}

void JetBridge::set_autoloads(const Array& autoloads){
    autoloads_ = autoloads;
    std::vector<std::string> names;

    for(int i = 0; i < autoloads.size(); ++i) names.push_back(utf8(Dictionary(autoloads[i]).get("name", "")));

    compileHost_.set_autoloads(std::move(names));
}

void JetBridge::set_scenes(const String& path, const Dictionary& others){
    scenePath_ = path;
    otherScenes_ = others;
}

void JetBridge::set_input_map(const Array& actions){
    actions_.clear();

    for(int i = 0; i < actions.size(); ++i){
        if(actions[i].get_type() != Variant::DICTIONARY) continue;

        const Dictionary entry = actions[i];
        jetstudio::InputAction action;
        action.name = utf8(entry.get("name", ""));
        const Array keys = entry.get("keys", Array());

        for(int k = 0; k < keys.size(); ++k) action.keys.push_back(utf8(keys[k]));

        actions_.push_back(std::move(action));
    }
}

Dictionary JetBridge::import_gltf(const PackedByteArray& file, const Dictionary& files, const Dictionary& options) const{
    Dictionary out;
    jetstudio::GltfImportOptions o;
    jetstudio::GltfModel model;
    std::string error;

    if(!gltfOptions(options, o)) error = "Invalid import options.";
    else loadGltf(file, files, o, model, error);

    out["error"] = gd(error);
    auto vec = [](jetstudio::Vec3 v){ return godot::Vector3(v.x, v.y, v.z); };
    Array nodes, parts, materials, images, skeletons;

    for(const auto& n : model.nodes){
        Dictionary item;
        item["name"] = gd(n.name); item["parent"] = n.parent; item["skin"] = n.skin; item["bone"] = n.bone;
        item["position"] = vec(n.position); item["rotation"] = vec(n.rotation); item["scale"] = vec(n.scale);
        Array list;

        for(int part : n.parts) list.push_back(part);

        item["parts"] = list;
        nodes.push_back(item);
    }

    for(const auto& p : model.parts){
        Dictionary item;
        item["name"] = gd(p.name); item["material"] = p.material; item["skin"] = p.skin; item["bone"] = p.bone;
        item["vertices"] = int64_t(p.mesh.vertices.size()); item["triangles"] = int64_t(p.mesh.indices.size() / 3);
        parts.push_back(item);
    }

    for(const auto& m : model.materials){
        Dictionary item;
        item["name"] = gd(m.name); item["color"] = int64_t(m.color); item["alpha"] = m.alpha; item["image"] = m.image; item["unlit"] = m.unlit;
        materials.push_back(item);
    }

    for(const auto& im : model.images){
        Dictionary item;
        PackedByteArray bytes;
        bytes.resize(int64_t(im.bytes.size()));

        if(!im.bytes.empty()) std::memcpy(bytes.ptrw(), im.bytes.data(), im.bytes.size());

        item["name"] = gd(im.name); item["mime"] = gd(im.mime); item["uri"] = gd(im.uri); item["bytes"] = bytes;
        images.push_back(item);
    }

    for(size_t s = 0; s < model.skeletons.size(); ++s){
        Dictionary item;
        Array bones, clips;

        for(const auto& b : model.skeletons[s].bones){
            Dictionary bone;
            bone["name"] = gd(b.name); bone["parent"] = b.parent; bone["position"] = vec(b.position); bone["scale"] = vec(b.scale);
            bone["rotation"] = godot::Quaternion(b.rotation.x, b.rotation.y, b.rotation.z, b.rotation.w);
            bones.push_back(bone);
        }

        for(const auto& c : model.skeletons[s].clips) clips.push_back(clipInfo(c, true));

        item["bones"] = bones; item["clips"] = clips; item["parent"] = model.skeletonParents[s];
        skeletons.push_back(item);
    }

    Array nodeClips;

    for(const auto& c : model.nodeClips) nodeClips.push_back(clipInfo(c, false));

    out["nodes"] = nodes; out["parts"] = parts; out["materials"] = materials; out["images"] = images; out["skeletons"] = skeletons;
    out["node_clips"] = nodeClips;
    return out;
}

Dictionary JetBridge::import_model(const String& obj, const String& mtl, const Dictionary& options) const{
    Dictionary out;
    jetstudio::ObjImportOptions o;
    std::vector<jetstudio::ObjPart> parts;
    std::vector<jetstudio::ObjMaterial> materials;
    std::string error;

    if(!importOptions(options, o)) error = "Invalid import options.";
    else jetstudio::importObj(utf8(obj), utf8(mtl), o, parts, materials, error);
    out["error"] = gd(error);
    Array partList, materialList;

    for(const auto& p : parts){
        Dictionary item;
        item["name"] = gd(p.name); item["object"] = gd(p.object); item["material"] = gd(p.material);
        item["vertices"] = int64_t(p.mesh.vertices.size()); item["triangles"] = int64_t(p.mesh.indices.size() / 3);
        jetstudio::Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};

        for(const auto& v : p.mesh.vertices){
            lo = {std::min(lo.x, v.position.x), std::min(lo.y, v.position.y), std::min(lo.z, v.position.z)};
            hi = {std::max(hi.x, v.position.x), std::max(hi.y, v.position.y), std::max(hi.z, v.position.z)};
        }

        item["aabb"] = AABB(godot::Vector3(lo.x, lo.y, lo.z), godot::Vector3(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z));
        partList.push_back(item);
    }

    for(const auto& m : materials){
        Dictionary item;
        item["name"] = gd(m.name); item["color"] = int64_t(m.color); item["texture"] = gd(m.texture);
        item["alpha"] = m.alpha; item["shininess"] = m.shininess;
        materialList.push_back(item);
    }

    out["parts"] = partList;
    out["materials"] = materialList;
    return out;
}

// Result of converting an image as the runtime would: {indexed, colors, bytes}; empty on error.
Dictionary JetBridge::texture_info(const Ref<Image>& image, const String& palette) const{
    Dictionary out;
    int mode = 0;
    Dictionary options;
    options["palette"] = palette;

    if(image.is_null() || image->is_empty() || !choice(options, "palette", mode, {"Auto", "Quantize", "RGB565"})) return out;

    const Ref<Image> rgba = rgba8(image);

    if(rgba.is_null()) return out;

    const PackedByteArray bytes = rgba->get_data();
    jetstudio::TextureAsset asset;
    std::string error;

    if(!jetstudio::makeTexture("", rgba->get_width(), rgba->get_height(), bytes.ptr(), asset, error, jetstudio::PaletteMode(mode)))
        return out;
    std::unordered_set<uint16_t> colors(asset.pixels.begin(), asset.pixels.end());
    out["indexed"] = !asset.palette.empty();
    out["colors"] = int64_t(asset.palette.empty() ? colors.size() : asset.palette.size());
    out["bytes"] = int64_t(asset.bytes());
    return out;
}

void JetBridge::set_editor_camera(const godot::Vector3& p, const godot::Vector3& r, double fov){
    runtime_.set_editor_camera({float(p.x), float(p.y), float(p.z)}, {float(r.x), float(r.y), float(r.z)}, float(fov));
}
void JetBridge::use_editor_camera(bool enabled){ runtime_.use_editor_camera(enabled); }
void JetBridge::set_wireframe(bool enabled){ runtime_.set_wireframe(enabled); }
bool JetBridge::preview_animation(int player, const String& name, double time){
    return runtime_.preview_animation(uint32_t(player), utf8(name), float(time));
}

void JetBridge::set_editor_canvas(bool enabled, double zoom, const godot::Vector2& origin){
    runtime_.set_editor_canvas(enabled, float(zoom), {float(origin.x), float(origin.y), 0});
}

void JetBridge::update(double delta){
    const auto start = std::chrono::steady_clock::now();
    runtime_.update(float(delta));
    scriptMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

Ref<ImageTexture> JetBridge::render_frame(){
    const auto start = std::chrono::steady_clock::now();
    runtime_.render();
    renderMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    const auto& pixels = runtime_.pixels();

    if(rgb_.size() != int64_t(pixels.size() * 3)) rgb_.resize(int64_t(pixels.size() * 3));

    auto* dst = rgb_.ptrw();

    for(size_t i = 0; i < pixels.size(); ++i){
        const auto c = pixels[i];
        const unsigned r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
        dst[3 * i] = uint8_t((r << 3) | (r >> 2)); dst[3 * i + 1] = uint8_t((g << 2) | (g >> 4)); dst[3 * i + 2] = uint8_t((b << 3) | (b >> 2));
    }

    const auto image = Image::create_from_data(runtime_.width(), runtime_.height(), false, Image::FORMAT_RGB8, rgb_);
    //ImageTexture::update() can not resize, so a new resolution needs a new texture.
    if(texture_.is_null() || texture_->get_width() != runtime_.width() || texture_->get_height() != runtime_.height())
        texture_ = ImageTexture::create_from_image(image);
    else texture_->update(image);
    return texture_;
}

Array JetBridge::play_start(){
    std::vector<jetstudio::ScriptDiagnostic> errors;
    Array out;

    if(runtime_.start(errors)) return out;

    for(const auto& e : errors){
        Dictionary item;
        item["path"] = gd(e.path); item["line"] = e.line; item["column"] = e.column; item["message"] = gd(e.message);
        out.push_back(item);
    }

    return out;
}
void JetBridge::play_stop(){ runtime_.stop(); }
bool JetBridge::is_playing() const{ return runtime_.playing(); }
void JetBridge::set_input(int mask){ runtime_.set_input(uint32_t(mask)); }

Array JetBridge::take_log(){
    Array out;

    for(const auto& line : runtime_.take_log()){
        Dictionary item;
        item["text"] = gd(line.text); item["error"] = line.error; item["path"] = gd(line.path); item["line"] = line.line;
        out.push_back(item);
    }

    return out;
}

int JetBridge::pick(int x, int y){ return runtime_.pick(x, y); }

// Snap Object to Floor: the move along Y that puts the node on the meshes below, null when there are none.
godot::Variant JetBridge::floor_drop(int id) const{
    float drop = 0;

    if(id <= 0 || !runtime_.floor_drop(uint32_t(id), drop)) return godot::Variant();

    return drop;
}

// A CollisionShape2D's outline in Jet pixels, as last placed (empty for other nodes).
godot::PackedVector2Array JetBridge::shape_outline(int id) const{
    godot::PackedVector2Array out;

    if(id <= 0) return out;

    const auto points = runtime_.shape_outline(uint32_t(id));

    for(size_t i = 0; i + 1 < points.size(); i += 2) out.push_back(godot::Vector2(points[i], points[i + 1]));

    return out;
}

// RAM on a board for the loaded description, in bytes (see jetstudio::MemoryReport).
Dictionary JetBridge::memory_estimate(bool textures_in_place) const{
    const auto report = runtime_.estimateMemory(textures_in_place);
    Dictionary out;
    out["engine"] = int64_t(report.engine);
    out["frames"] = int64_t(report.frames);
    out["field"] = int64_t(report.field);
    out["textures"] = int64_t(report.textures);
    out["scripts"] = int64_t(report.scripts);
    Array scenes;

    for(const auto& s : report.scenes){
        Dictionary d;
        d["scene"] = gd(s.scene);
        d["nodes"] = int64_t(s.nodes);
        d["meshes"] = int64_t(s.meshes);
        d["particles"] = int64_t(s.particles);
        d["triangles"] = int64_t(s.triangles);
        d["loading"] = int64_t(s.loading);
        d["total"] = int64_t(s.total());
        scenes.push_back(d);
    }

    out["scenes"] = scenes;
    return out;
}

// Where a 2D node or Control was last drawn, in Jet pixels; empty when it was not.
Rect2i JetBridge::drawn_rect(int id) const{
    int x = 0, y = 0, w = 0, h = 0;

    if(id <= 0 || !runtime_.drawn_rect(uint32_t(id), x, y, w, h)) return {};

    return Rect2i(x, y, w, h);
}

Dictionary JetBridge::compile_script(const String& source, const String& path) const{
    const auto result = jetscript::compile(utf8(source), utf8(path), compileHost_);
    Dictionary out;
    out["ok"] = result.errors.empty();
    out["errors"] = diagnostics(result.errors);
    out["warnings"] = diagnostics(result.warnings);

    if(!result.script) return out;

    const auto& script = *result.script;
    out["base"] = gd(script.baseClass());
    Array exports, members, functions;

    for(const auto& e : script.exports()){
        Dictionary item;
        item["name"] = gd(e.name); item["type"] = jetscript::type_name(e.type); item["default"] = toVariant(e.default_value);
        item["line"] = e.line;

        if(e.hasRange){ Array range; range.push_back(e.min); range.push_back(e.max); range.push_back(e.step); item["range"] = range; }
        exports.push_back(item);
    }

    for(const auto& m : script.members()){
        Dictionary item;
        item["name"] = gd(m.name); item["type"] = jetscript::type_name(m.type); item["line"] = m.line;
        item["exported"] = m.exported; item["onready"] = m.onready; item["constant"] = m.constant;
        members.push_back(item);
    }

    for(const auto& f : script.functions()){
        Dictionary item;
        Array args;

        for(const auto& a : f.arguments) args.push_back(gd(a));

        item["name"] = gd(f.name); item["line"] = f.line; item["arguments"] = args;
        functions.push_back(item);
    }

    Array signals;

    for(const auto& sig : script.signals()){
        Dictionary item;
        Array args;

        for(const auto& a : sig.arguments) args.push_back(gd(a));

        item["name"] = gd(sig.name); item["arguments"] = args;
        signals.push_back(item);
    }

    out["exports"] = exports; out["members"] = members; out["functions"] = functions; out["signals"] = signals;
    return out;
}

Array JetBridge::class_db() const{
    Array out;

    for(const auto& c : compileHost_.classes()){
        Dictionary item;
        Array properties, methods;

        for(const auto& p : c.properties){
            Dictionary prop;
            prop["name"] = gd(p.name); prop["type"] = jetscript::type_name(p.type); prop["read_only"] = p.read_only;
            properties.push_back(prop);
        }

        for(const auto& m : c.methods){
            Dictionary method;
            method["name"] = gd(m.name); method["min_args"] = m.min_args; method["max_args"] = m.max_args;
            methods.push_back(method);
        }

        Array signals;

        for(const auto& sig : c.signals){
            Dictionary signal;
            Array args;

            for(const auto& a : sig.arguments) args.push_back(gd(a));

            signal["name"] = gd(sig.name); signal["arguments"] = args;
            signals.push_back(signal);
        }

        item["name"] = gd(c.name); item["base"] = gd(c.base); item["properties"] = properties; item["methods"] = methods;
        item["signals"] = signals;
        out.push_back(item);
    }

    return out;
}

Dictionary JetBridge::node_state(int id) const{
    Dictionary out;
    jetstudio::NodeDesc n;

    if(id <= 0 || !runtime_.node_state(uint32_t(id), n)) return out;

    out["position"] = godot::Vector3(n.position.x, n.position.y, n.position.z);
    out["rotation"] = godot::Vector3(n.rotation.x, n.rotation.y, n.rotation.z);
    out["scale"] = godot::Vector3(n.scale.x, n.scale.y, n.scale.z);
    out["visible"] = n.visible;
    out["frame"] = n.frame;
    return out;
}

Dictionary JetBridge::statistics() const{
    Dictionary d;
    d["render_ms"] = renderMs_;
    d["script_ms"] = scriptMs_;
    d["triangles"] = runtime_.triangles();
    d["particles"] = runtime_.liveParticles();
    d["nodes"] = int(runtime_.description().nodes.size());
    d["meshes"] = int(runtime_.meshCount());
    d["framebuffer_bytes"] = int64_t(runtime_.framebuffer_bytes());
    d["width"] = runtime_.width();
    d["height"] = runtime_.height();
    return d;
}

PackedByteArray JetBridge::export_pack() const{
    std::string error;
    const auto pack = jetstudio::encode_pack(runtime_.description(), error);

    if(pack.empty()) godot::UtilityFunctions::push_error(gd("Export failed: " + error));

    PackedByteArray result;
    result.resize(int64_t(pack.size()));

    if(!pack.empty()) std::copy(pack.begin(), pack.end(), result.ptrw());

    return result;
}

PackedByteArray JetBridge::frame_bytes() const{ return rgb_; }
