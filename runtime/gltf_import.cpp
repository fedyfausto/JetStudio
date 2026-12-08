#include "gltf_import.hpp"
#include "obj_import.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>

namespace jetstudio{
    namespace{

        // A small JSON tree: glTF documents are a few kilobytes of structure around binary buffers.
        struct Json{
            enum Kind : uint8_t{ Null, Bool, Number, String, Array, Object } kind = Null;
            bool boolean = false;
            double number = 0;
            std::string text;
            std::vector<Json> items;
            std::vector<std::pair<std::string, Json>> fields;

            static const Json& none(){ static const Json empty; return empty; }
            const Json& operator[](std::string_view key) const{
                for(const auto& f : fields) if(f.first == key) return f.second;

                return none();
            }
            const Json& operator[](size_t i) const{ return i < items.size() ? items[i] : none(); }
            bool has(std::string_view key) const{ return &(*this)[key] != &none(); }
            double num(double fallback = 0) const{ return kind == Number ? number : fallback; }
            int index(int fallback = -1) const{ return kind == Number && number >= 0 && number < 1e9 ? int(number) : fallback; }
            size_t size() const{ return items.size(); }
        };

        class JsonParser{
            public:
                explicit JsonParser(std::string_view text) : t_(text){}
                bool parse(Json& out){ space(); return value(out, 0); }

            private:
                std::string_view t_;
                size_t i_ = 0;

                void space(){ while(i_ < t_.size() && (t_[i_] == ' ' || t_[i_] == '\n' || t_[i_] == '\r' || t_[i_] == '\t')) ++i_; }
                bool literal(std::string_view word){
                    if(t_.substr(i_, word.size()) != word) return false;

                    i_ += word.size();
                    return true;
                }
                bool string(std::string& out){
                    if(i_ >= t_.size() || t_[i_] != '"') return false;

                    ++i_;

                    while(i_ < t_.size() && t_[i_] != '"'){
                        char c = t_[i_++];

                        if(c != '\\'){ out += c; continue; }

                        if(i_ >= t_.size()) return false;

                        c = t_[i_++];

                        if(c == 'n') out += '\n';
                        else if(c == 't') out += '\t';
                        else if(c == 'r') out += '\r';
                        else if(c == 'b') out += '\b';
                        else if(c == 'f') out += '\f';
                        else if(c == 'u'){
                            if(i_ + 4 > t_.size()) return false;

                            const unsigned code = unsigned(std::strtoul(std::string(t_.substr(i_, 4)).c_str(), nullptr, 16));
                            i_ += 4;

                            //names only: anything past Latin-1 becomes '?'
                            if(code < 0x80) out += char(code);
                            else if(code < 0x800){ out += char(0xC0 | code >> 6); out += char(0x80 | (code & 0x3F)); }
                            else out += '?';
                        } else {
                            out += c;
                        }
                    }

                    if(i_ >= t_.size()) return false;

                    ++i_;
                    return true;
                }
                bool value(Json& v, int depth){
                    if(depth > 64 || i_ >= t_.size()) return false;

                    const char c = t_[i_];

                    if(c == '{'){
                        v.kind = Json::Object;
                        ++i_;
                        space();

                        if(i_ < t_.size() && t_[i_] == '}'){ ++i_; return true; }

                        for(;;){
                            std::pair<std::string, Json> field;
                            space();

                            if(!string(field.first)) return false;

                            space();

                            if(i_ >= t_.size() || t_[i_++] != ':') return false;

                            space();

                            if(!value(field.second, depth + 1)) return false;

                            v.fields.push_back(std::move(field));
                            space();

                            if(i_ < t_.size() && t_[i_] == ','){ ++i_; continue; }

                            if(i_ < t_.size() && t_[i_] == '}'){ ++i_; return true; }

                            return false;
                        }
                    }

                    if(c == '['){
                        v.kind = Json::Array;
                        ++i_;
                        space();

                        if(i_ < t_.size() && t_[i_] == ']'){ ++i_; return true; }

                        for(;;){
                            Json item;
                            space();

                            if(!value(item, depth + 1)) return false;

                            v.items.push_back(std::move(item));
                            space();

                            if(i_ < t_.size() && t_[i_] == ','){ ++i_; continue; }

                            if(i_ < t_.size() && t_[i_] == ']'){ ++i_; return true; }

                            return false;
                        }
                    }

                    if(c == '"'){ v.kind = Json::String; return string(v.text); }

                    if(literal("true")){ v.kind = Json::Bool; v.boolean = true; return true; }

                    if(literal("false")){ v.kind = Json::Bool; return true; }

                    if(literal("null")) return true;

                    const size_t start = i_;

                    while(i_ < t_.size() && (std::isdigit(uint8_t(t_[i_])) || t_[i_] == '-' || t_[i_] == '+' || t_[i_] == '.' || t_[i_] == 'e'
                                             || t_[i_] == 'E')) ++i_;

                    if(i_ == start) return false;

                    v.kind = Json::Number;
                    v.number = std::strtod(std::string(t_.substr(start, i_ - start)).c_str(), nullptr);
                    return std::isfinite(v.number);
                }
        };

        bool base64(std::string_view in, std::vector<uint8_t>& out){
            uint32_t bits = 0;
            int count = 0;

            for(char c : in){
                int v;

                if(c >= 'A' && c <= 'Z') v = c - 'A';
                else if(c >= 'a' && c <= 'z') v = c - 'a' + 26;
                else if(c >= '0' && c <= '9') v = c - '0' + 52;
                else if(c == '+') v = 62;
                else if(c == '/') v = 63;
                else if(c == '=') break;
                else return false;

                bits = bits << 6 | uint32_t(v);
                count += 6;

                if(count >= 8){
                    count -= 8;
                    out.push_back(uint8_t(bits >> count));
                }
            }

            return true;
        }

        // "data:...;base64,..." or a file next to the model
        bool resource(const std::string& uri, const std::function<bool(const std::string&, std::vector<uint8_t>&)>& load,
                      std::vector<uint8_t>& out){
            if(uri.rfind("data:", 0) == 0){
                const size_t comma = uri.find(',');
                return comma != std::string::npos && base64(std::string_view(uri).substr(comma + 1), out);
            }

            return load && load(uri, out);
        }

        Quat quatOf(const Basis& r){
            const float trace = r.m[0][0] + r.m[1][1] + r.m[2][2];
            Quat q;

            if(trace > 0){
                const float s = std::sqrt(trace + 1) * 2;
                q = {(r.m[2][1] - r.m[1][2]) / s, (r.m[0][2] - r.m[2][0]) / s, (r.m[1][0] - r.m[0][1]) / s, s / 4};
            } else if(r.m[0][0] > r.m[1][1] && r.m[0][0] > r.m[2][2]){
                const float s = std::sqrt(1 + r.m[0][0] - r.m[1][1] - r.m[2][2]) * 2;
                q = {s / 4, (r.m[0][1] + r.m[1][0]) / s, (r.m[0][2] + r.m[2][0]) / s, (r.m[2][1] - r.m[1][2]) / s};
            } else if(r.m[1][1] > r.m[2][2]){
                const float s = std::sqrt(1 + r.m[1][1] - r.m[0][0] - r.m[2][2]) * 2;
                q = {(r.m[0][1] + r.m[1][0]) / s, s / 4, (r.m[1][2] + r.m[2][1]) / s, (r.m[0][2] - r.m[2][0]) / s};
            } else {
                const float s = std::sqrt(1 + r.m[2][2] - r.m[0][0] - r.m[1][1]) * 2;
                q = {(r.m[0][2] + r.m[2][0]) / s, (r.m[1][2] + r.m[2][1]) / s, s / 4, (r.m[1][0] - r.m[0][1]) / s};
            }

            return q;
        }

        struct Trs{ Vec3 position{}, scale{1, 1, 1}; Quat rotation{}; };

        Trs trsOf(const Transform& t){
            Trs out;
            out.position = t.origin;
            const Basis rotation = t.basis.orthonormalized(&out.scale);
            out.rotation = quatOf(rotation);
            return out;
        }

        // linear to sRGB, for colours as the Inspector shows them
        uint32_t srgb(const Json& factor){
            uint32_t c = 0;

            for(int i = 0; i < 3; ++i){
                const float linear = std::clamp(float(factor[size_t(i)].num(1)), 0.0f, 1.0f);
                const float s = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1 / 2.4f) - 0.055f;
                c = c << 8 | uint32_t(std::lround(s * 255));
            }

            return c;
        }

        class Reader{
            public:
                Reader(const Json& doc, std::vector<std::vector<uint8_t>>& buffers) : doc_(doc), buffers_(buffers){}
                std::string error;

                // `components` floats per element; normalized integers become 0..1 (or -1..1)
                bool floats(int index, int components, std::vector<float>& out){
                    const uint8_t* data;
                    size_t count, stride;
                    int type;
                    bool normalized;

                    if(!view(index, components, data, count, stride, type, normalized)) return false;

                    out.resize(count * size_t(components));

                    for(size_t e = 0; e < count; ++e)
                        for(int c = 0; c < components; ++c) out[e * size_t(components) + size_t(c)] = read(data + e * stride, c, type, normalized);

                    return true;
                }
                bool integers(int index, int components, std::vector<uint32_t>& out){
                    const uint8_t* data;
                    size_t count, stride;
                    int type;
                    bool normalized;

                    if(!view(index, components, data, count, stride, type, normalized)) return false;

                    if(type == 5126){ error = "Integer data stored as floats."; return false; }

                    out.resize(count * size_t(components));

                    for(size_t e = 0; e < count; ++e)
                        for(int c = 0; c < components; ++c) out[e * size_t(components) + size_t(c)] = uint32_t(read(data + e * stride, c, type, false));

                    return true;
                }

            private:
                const Json& doc_;
                std::vector<std::vector<uint8_t>>& buffers_;

                static int sizeOf(int type){ return type == 5120 || type == 5121 ? 1 : type == 5122 || type == 5123 ? 2 : 4; }
                static float read(const uint8_t* element, int c, int type, bool normalized){
                    const uint8_t* p = element + size_t(c) * size_t(sizeOf(type));

                    switch(type){
                        case 5120:{ const auto v = int8_t(*p); return normalized ? std::max(v / 127.0f, -1.0f) : v; }
                        case 5121: return normalized ? *p / 255.0f : *p;
                        case 5122:{ int16_t v; std::memcpy(&v, p, 2); return normalized ? std::max(v / 32767.0f, -1.0f) : v; }
                        case 5123:{ uint16_t v; std::memcpy(&v, p, 2); return normalized ? v / 65535.0f : v; }
                        case 5125:{ uint32_t v; std::memcpy(&v, p, 4); return float(v); }
                        default:{ float v; std::memcpy(&v, p, 4); return v; }
                    }
                }
                bool view(int index, int components, const uint8_t*& data, size_t& count, size_t& stride, int& type, bool& normalized){
                    const Json& a = doc_["accessors"][size_t(index)];
                    static const std::map<std::string, int> sizes{{"SCALAR", 1}, {"VEC2", 2}, {"VEC3", 3}, {"VEC4", 4}, {"MAT4", 16}};
                    const auto found = sizes.find(a["type"].text);

                    if(a.kind != Json::Object || found == sizes.end() || found->second != components){ error = "Unexpected accessor."; return false; }

                    if(a.has("sparse")){ error = "Sparse accessors are not supported."; return false; }

                    type = a["componentType"].index();
                    normalized = a["normalized"].boolean;
                    count = size_t(a["count"].index(0));

                    if(type != 5120 && type != 5121 && type != 5122 && type != 5123 && type != 5125 && type != 5126){ error = "Unknown component type."; return false; }

                    const Json& v = doc_["bufferViews"][size_t(a["bufferView"].index())];
                    const int buffer = v["buffer"].index();

                    if(v.kind != Json::Object || buffer < 0 || size_t(buffer) >= buffers_.size()){ error = "Missing buffer."; return false; }

                    const size_t element = size_t(sizeOf(type)) * size_t(components);
                    stride = v.has("byteStride") ? size_t(v["byteStride"].index(0)) : element;
                    const size_t start = size_t(v["byteOffset"].index(0)) + size_t(a["byteOffset"].index(0));
                    const auto& bytes = buffers_[size_t(buffer)];

                    if(stride < element || count == 0 || start + (count - 1) * stride + element > bytes.size()
                       || start + (count - 1) * stride + element > size_t(v["byteOffset"].index(0)) + size_t(v["byteLength"].index(0))){
                        error = "Accessor out of its buffer.";
                        return false;
                    }

                    data = bytes.data() + start;
                    return true;
                }
        };

        std::string unique(std::map<std::string, int>& used, std::string name){
            const int n = used[name]++;
            return n ? name + "_" + std::to_string(n + 1) : name;
        }
    }

    bool importGltf(const std::vector<uint8_t>& file, const std::function<bool(const std::string&, std::vector<uint8_t>&)>& load,
                    const GltfImportOptions& options, GltfModel& out, std::string& error){
        out = {};
        std::string_view text;
        std::vector<uint8_t> binary;

        //GLB: a header, a JSON chunk and an optional binary chunk
        if(file.size() >= 20 && std::memcmp(file.data(), "glTF", 4) == 0){
            uint32_t jsonLength;
            std::memcpy(&jsonLength, file.data() + 12, 4);

            if(20 + size_t(jsonLength) > file.size()){ error = "Damaged .glb file."; return false; }

            text = std::string_view(reinterpret_cast<const char*>(file.data()) + 20, jsonLength);
            const size_t next = 20 + size_t(jsonLength);

            if(next + 8 <= file.size()){
                uint32_t binLength;
                std::memcpy(&binLength, file.data() + next, 4);

                if(next + 8 + size_t(binLength) > file.size()){ error = "Damaged .glb file."; return false; }

                binary.assign(file.begin() + std::ptrdiff_t(next + 8), file.begin() + std::ptrdiff_t(next + 8 + binLength));
            }
        } else {
            text = std::string_view(reinterpret_cast<const char*>(file.data()), file.size());
        }

        Json doc;

        if(!JsonParser(text).parse(doc) || doc.kind != Json::Object){ error = "The glTF file is not valid JSON."; return false; }

        if(doc["asset"]["version"].text.rfind("2", 0) != 0){ error = "Only glTF 2.0 files are supported."; return false; }

        std::vector<std::vector<uint8_t>> buffers;

        for(size_t i = 0; i < doc["buffers"].size(); ++i){
            const Json& b = doc["buffers"][i];
            std::vector<uint8_t> bytes;

            if(!b.has("uri")) bytes = binary;
            else if(!resource(b["uri"].text, load, bytes)){ error = "Missing buffer file " + b["uri"].text + "."; return false; }

            buffers.push_back(std::move(bytes));
        }

        Reader reader(doc, buffers);
        const float scale = options.scale;

        //images and materials
        for(size_t i = 0; i < doc["images"].size(); ++i){
            const Json& im = doc["images"][i];
            GltfImage image;
            image.name = im["name"].text.empty() ? "image" + std::to_string(i) : im["name"].text;
            image.mime = im["mimeType"].text;

            if(im.has("bufferView")){
                const Json& v = doc["bufferViews"][size_t(im["bufferView"].index())];
                const int buffer = v["buffer"].index();
                const size_t start = size_t(v["byteOffset"].index(0)), length = size_t(v["byteLength"].index(0));

                if(buffer < 0 || size_t(buffer) >= buffers.size() || start + length > buffers[size_t(buffer)].size()){ error = "Damaged image."; return false; }

                image.bytes.assign(buffers[size_t(buffer)].begin() + std::ptrdiff_t(start), buffers[size_t(buffer)].begin() + std::ptrdiff_t(start + length));
            } else if(im["uri"].text.rfind("data:", 0) == 0){
                if(!resource(im["uri"].text, load, image.bytes)){ error = "Damaged image."; return false; }

                image.mime = im["uri"].text.substr(5, im["uri"].text.find(';') - 5);
            } else {
                image.uri = im["uri"].text;
            }

            out.images.push_back(std::move(image));
        }

        for(size_t i = 0; i < doc["materials"].size(); ++i){
            const Json& m = doc["materials"][i];
            const Json& pbr = m["pbrMetallicRoughness"];
            GltfMaterial material;
            material.name = m["name"].text.empty() ? "material" + std::to_string(i) : m["name"].text;

            if(pbr.has("baseColorFactor")){
                material.color = srgb(pbr["baseColorFactor"]);

                if(m["alphaMode"].text == "BLEND") material.alpha = float(pbr["baseColorFactor"][3].num(1));
            }

            if(pbr.has("baseColorTexture")) material.image = doc["textures"][size_t(pbr["baseColorTexture"]["index"].index())]["source"].index();

            material.unlit = m["extensions"].has("KHR_materials_unlit");
            out.materials.push_back(std::move(material));
        }

        //the node tree
        const size_t count = doc["nodes"].size();
        std::vector<int> parent(count, -1);
        std::vector<Trs> local(count);

        for(size_t i = 0; i < count; ++i){
            const Json& n = doc["nodes"][i];

            for(const auto& child : n["children"].items)
                if(child.index() >= 0 && size_t(child.index()) < count) parent[size_t(child.index())] = int(i);

            if(n.has("matrix")){
                Transform t;

                for(int c = 0; c < 4; ++c)
                    for(int r = 0; r < 3; ++r){
                        const float v = float(n["matrix"][size_t(c * 4 + r)].num(c == r ? 1 : 0));

                        if(c < 3) t.basis.m[r][c] = v;
                        else (r == 0 ? t.origin.x : r == 1 ? t.origin.y : t.origin.z) = v;
                    }

                local[i] = trsOf(t);
            } else {
                const Json& tr = n["translation"], & ro = n["rotation"], & sc = n["scale"];
                local[i].position = {float(tr[0].num()), float(tr[1].num()), float(tr[2].num())};
                local[i].rotation = {float(ro[0].num()), float(ro[1].num()), float(ro[2].num()), float(ro[3].num(1))};
                local[i].scale = {float(sc[0].num(1)), float(sc[1].num(1)), float(sc[2].num(1))};
            }

            local[i].position = local[i].position * scale;
        }

        //bones: each joint belongs to the first skin that lists it
        std::vector<int> jointSkin(count, -1), jointBone(count, -1);
        std::vector<int> skeletonParent;

        for(size_t s = 0; s < doc["skins"].size() && out.skeletons.size() < MaxSkeletons; ++s){
            const Json& skin = doc["skins"][s];

            if(skin["joints"].size() > MaxBones){ error = "A skin has more than 128 bones."; return false; }

            for(size_t j = 0; j < skin["joints"].size(); ++j){
                const int node = skin["joints"][j].index();

                if(node >= 0 && size_t(node) < count && jointSkin[size_t(node)] < 0){ jointSkin[size_t(node)] = int(s); jointBone[size_t(node)] = int(j); }
            }

            SkeletonAsset skeleton;
            skeleton.path = "skin" + std::to_string(s);
            out.skeletons.push_back(std::move(skeleton));
            skeletonParent.push_back(-2);
        }

        //the nodes that are not bones become GltfNodes; a child of a bone hangs from it
        std::vector<int> nodeIndex(count, -1);
        std::map<std::string, int> names;

        std::function<void(int)> visit = [&](int i){
            if(jointSkin[size_t(i)] < 0){
                GltfNode node;
                const Json& n = doc["nodes"][size_t(i)];
                node.name = unique(names, n["name"].text.empty() ? "Node" + std::to_string(i) : n["name"].text);
                const int p = parent[size_t(i)];

                if(p >= 0 && jointSkin[size_t(p)] >= 0){ node.skin = jointSkin[size_t(p)]; node.bone = jointBone[size_t(p)]; }
                else if(p >= 0) node.parent = nodeIndex[size_t(p)];

                node.position = local[size_t(i)].position;
                node.scale = local[size_t(i)].scale;
                const Vec3 e = local[size_t(i)].rotation.basis().euler();
                node.rotation = {e.x * 180 / Pi, e.y * 180 / Pi, e.z * 180 / Pi};
                nodeIndex[size_t(i)] = int(out.nodes.size());
                out.nodes.push_back(std::move(node));
            } else {
                //a bone: its parent bone, or the node its skeleton hangs from
                const int s = jointSkin[size_t(i)], p = parent[size_t(i)];
                SkeletonBone bone;
                bone.name = doc["nodes"][size_t(i)]["name"].text.empty() ? "Bone" + std::to_string(jointBone[size_t(i)]) : doc["nodes"][size_t(i)]["name"].text;
                bone.position = local[size_t(i)].position;
                bone.rotation = local[size_t(i)].rotation;
                bone.scale = local[size_t(i)].scale;

                if(p >= 0 && jointSkin[size_t(p)] == s) bone.parent = int16_t(jointBone[size_t(p)]);
                else if(skeletonParent[size_t(s)] == -2) skeletonParent[size_t(s)] = p >= 0 ? nodeIndex[size_t(p)] : -1;

                auto& bones = out.skeletons[size_t(s)].bones;

                if(bones.size() <= size_t(jointBone[size_t(i)])) bones.resize(size_t(jointBone[size_t(i)]) + 1);

                bones[size_t(jointBone[size_t(i)])] = std::move(bone);
            }

            for(const auto& child : doc["nodes"][size_t(i)]["children"].items)
                if(child.index() >= 0 && size_t(child.index()) < count && parent[size_t(child.index())] == i) visit(child.index());
        };

        for(size_t i = 0; i < count; ++i) if(parent[i] < 0) visit(int(i));

        //meshes: one part per primitive, or per bone for a skinned one
        std::map<std::string, int> partNames;

        for(size_t i = 0; i < count; ++i){
            const Json& n = doc["nodes"][i];
            const int meshIndex = n["mesh"].index();

            if(meshIndex < 0 || jointSkin[i] >= 0) continue;

            const Json& mesh = doc["meshes"][size_t(meshIndex)];
            const int skinIndex = n["skin"].index();
            const bool skinned = skinIndex >= 0 && size_t(skinIndex) < out.skeletons.size();
            const std::string base = mesh["name"].text.empty() ? out.nodes[size_t(nodeIndex[i])].name : mesh["name"].text;
            std::vector<Transform> inverseBind;

            if(skinned){
                const Json& skin = doc["skins"][size_t(skinIndex)];
                std::vector<float> matrices;

                if(skin.has("inverseBindMatrices") && !reader.floats(skin["inverseBindMatrices"].index(), 16, matrices)){ error = reader.error; return false; }

                inverseBind.resize(skin["joints"].size());

                for(size_t j = 0; j < inverseBind.size() && (j + 1) * 16 <= matrices.size(); ++j){
                    for(int c = 0; c < 3; ++c) for(int r = 0; r < 3; ++r) inverseBind[j].basis.m[r][c] = matrices[j * 16 + size_t(c * 4 + r)];

                    inverseBind[j].origin = Vec3{matrices[j * 16 + 12], matrices[j * 16 + 13], matrices[j * 16 + 14]} * scale;
                }
            }

            for(size_t k = 0; k < mesh["primitives"].size(); ++k){
                const Json& primitive = mesh["primitives"][k];

                if(primitive.has("mode") && primitive["mode"].index() != 4) continue;

                const Json& attributes = primitive["attributes"];
                std::vector<float> positions, normals, uvs, weights;
                std::vector<uint32_t> indices, joints;

                if(!reader.floats(attributes["POSITION"].index(), 3, positions)
                   || (attributes.has("NORMAL") && !reader.floats(attributes["NORMAL"].index(), 3, normals))
                   || (attributes.has("TEXCOORD_0") && !reader.floats(attributes["TEXCOORD_0"].index(), 2, uvs))
                   || (primitive.has("indices") && !reader.integers(primitive["indices"].index(), 1, indices))){ error = reader.error; return false; }

                const size_t vertices = positions.size() / 3;

                if(!primitive.has("indices")) for(uint32_t v = 0; v < vertices; ++v) indices.push_back(v);

                if(skinned && (!reader.integers(attributes["JOINTS_0"].index(), 4, joints) || !reader.floats(attributes["WEIGHTS_0"].index(), 4, weights))){
                    error = reader.error;
                    return false;
                }

                //smooth normals where the file has none
                if(normals.empty()){
                    normals.assign(positions.size(), 0);

                    for(size_t t = 0; t + 2 < indices.size(); t += 3){
                        const auto at = [&](uint32_t v){ return Vec3{positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2]}; };
                        const Vec3 a = at(indices[t]), face = (at(indices[t + 1]) - a).cross(at(indices[t + 2]) - a);

                        for(int c = 0; c < 3; ++c){ normals[indices[t + size_t(c)] * 3] += face.x; normals[indices[t + size_t(c)] * 3 + 1] += face.y; normals[indices[t + size_t(c)] * 3 + 2] += face.z; }
                    }
                }

                auto vertex = [&](uint32_t v, const Transform* into){
                    MeshVertex out;
                    out.position = Vec3{positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2]} * scale;
                    out.normal = Vec3{normals[v * 3], normals[v * 3 + 1], normals[v * 3 + 2]}.normalized();

                    if(into){
                        out.position = into->xform(out.position);
                        out.normal = into->basis.xform(out.normal).normalized();
                    }

                    if(!uvs.empty()){ out.u = uvs[v * 2]; out.v = uvs[v * 2 + 1]; }

                    return out;
                };

                //each vertex follows the bone that weighs most on it; a triangle follows most of its vertices
                std::map<int, std::vector<uint32_t>> groups;

                for(size_t t = 0; t + 2 < indices.size(); t += 3){
                    if(indices[t] >= vertices || indices[t + 1] >= vertices || indices[t + 2] >= vertices){ error = "Damaged mesh indices."; return false; }

                    int bone = -1;

                    if(skinned){
                        int votes[3];

                        for(int c = 0; c < 3; ++c){
                            const uint32_t v = indices[t + size_t(c)];
                            int best = 0;

                            for(int w = 1; w < 4; ++w) if(weights[v * 4 + size_t(w)] > weights[v * 4 + size_t(best)]) best = w;

                            votes[c] = int(joints[v * 4 + size_t(best)]);
                        }

                        bone = votes[1] == votes[2] ? votes[1] : votes[0];

                        if(bone < 0 || size_t(bone) >= inverseBind.size()){ error = "A vertex follows a missing bone."; return false; }
                    }

                    auto& group = groups[bone];
                    group.insert(group.end(), {indices[t], indices[t + 1], indices[t + 2]});
                }

                for(const auto& [bone, triangles] : groups){
                    GltfPart part;
                    part.material = primitive["material"].index();
                    part.skin = skinned ? skinIndex : -1;
                    part.bone = bone;
                    std::string name = base + (mesh["primitives"].size() > 1 ? "_" + std::to_string(k) : "");

                    if(bone >= 0) name += "_" + out.skeletons[size_t(skinIndex)].bones[size_t(bone)].name;

                    part.name = unique(partNames, name);
                    std::map<uint32_t, uint16_t> remap;

                    for(uint32_t v : triangles){
                        auto found = remap.find(v);

                        if(found == remap.end()){
                            if(part.mesh.vertices.size() >= MaxMeshVertices){ error = part.name + " has more than 65535 vertices."; return false; }

                            found = remap.emplace(v, uint16_t(part.mesh.vertices.size())).first;
                            part.mesh.vertices.push_back(vertex(v, bone >= 0 ? &inverseBind[size_t(bone)] : nullptr));
                        }

                        part.mesh.indices.push_back(found->second);
                    }

                    if(options.reduce < 100) reduceMesh(part.mesh, std::max<uint32_t>(options.reduce, 5));

                    if(options.generate_lods) generateLods(part.mesh);

                    if(bone < 0) out.nodes[size_t(nodeIndex[i])].parts.push_back(int(out.parts.size()));

                    out.parts.push_back(std::move(part));
                }
            }
        }

        //animations: the channels that move bones, one clip per animation in every skeleton it touches; the others move nodes
        for(size_t a = 0; a < doc["animations"].size(); ++a){
            const Json& animation = doc["animations"][a];
            std::map<int, SkeletalClip> clips;
            SkeletalClip nodeClip;

            for(const auto& channel : animation["channels"].items){
                const int node = channel["target"]["node"].index();
                const std::string& path = channel["target"]["path"].text;
                const bool bone = node >= 0 && size_t(node) < count && jointSkin[size_t(node)] >= 0;

                if(node < 0 || size_t(node) >= count || (!bone && nodeIndex[size_t(node)] < 0)) continue;

                const uint8_t kind = path == "translation" ? 0 : path == "rotation" ? 1 : path == "scale" ? 2 : 3;

                if(kind == 3) continue;

                const Json& sampler = animation["samplers"][size_t(channel["sampler"].index())];
                const int width = kind == 1 ? 4 : 3;
                BoneChannel bc;
                bc.bone = uint16_t(bone ? jointBone[size_t(node)] : nodeIndex[size_t(node)]);
                bc.kind = kind;
                bc.step = sampler["interpolation"].text == "STEP";
                std::vector<float> values;

                if(!reader.floats(sampler["input"].index(), 1, bc.times) || !reader.floats(sampler["output"].index(), width, values)){ error = reader.error; return false; }

                //CUBICSPLINE keeps in-tangent, value, out-tangent: the values alone, blended linearly
                const bool cubic = sampler["interpolation"].text == "CUBICSPLINE";

                for(size_t k = 0; k < bc.times.size(); ++k){
                    const size_t at = (cubic ? k * 3 + 1 : k) * size_t(width);

                    if(at + size_t(width) > values.size()){ error = "Damaged animation."; return false; }

                    for(int c = 0; c < width; ++c) bc.values.push_back(values[at + size_t(c)] * (kind == 0 ? scale : 1));
                }

                auto& clip = bone ? clips[jointSkin[size_t(node)]] : nodeClip;
                clip.length = std::max(clip.length, bc.times.empty() ? 0.0f : bc.times.back());
                clip.channels.push_back(std::move(bc));
            }

            std::string name = animation["name"].text.empty() ? "Animation" + std::to_string(a) : animation["name"].text;

            //animation names hold 80 bytes, cut on a whole UTF-8 character
            if(name.size() > 80){
                size_t end = 80;

                while(end > 0 && (uint8_t(name[end]) & 0xc0) == 0x80) --end;

                name.resize(end);
            }

            for(auto& [skin, clip] : clips){
                clip.name = name;
                out.skeletons[size_t(skin)].clips.push_back(std::move(clip));
            }

            if(!nodeClip.channels.empty()){
                nodeClip.name = name;
                out.nodeClips.push_back(std::move(nodeClip));
            }
        }

        //a skeleton with no bones listed by the file keeps empty names; it would never draw
        for(size_t s = 0; s < out.skeletons.size(); ++s)
            for(auto& bone : out.skeletons[s].bones) if(bone.name.empty()) bone.name = "Bone";

        if(out.parts.empty()){ error = "The glTF file contains no triangles."; return false; }

        for(int p : skeletonParent) out.skeletonParents.push_back(p < 0 ? -1 : p);

        return true;
    }

}
