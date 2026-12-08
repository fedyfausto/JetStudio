#include "obj_import.hpp"
#include "meshoptimizer.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>
#include <tuple>

namespace jetstudio{
    namespace{

        std::string_view trim(std::string_view s){
            while(!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);

            while(!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);

            return s;
        }

        std::vector<std::string_view> fields(std::string_view s){
            std::vector<std::string_view> out;
            size_t i = 0;

            while(i < s.size()){
                while(i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;

                const size_t start = i;

                while(i < s.size() && s[i] != ' ' && s[i] != '\t') ++i;

                if(i > start) out.push_back(s.substr(start, i - start));
            }

            return out;
        }

        bool number(std::string_view text, float& out){
            const std::string copy(text);
            char* end = nullptr;
            const double value = std::strtod(copy.c_str(), &end);

            //beyond the float range the conversion is undefined
            if(end == copy.c_str() || !std::isfinite(value) || std::abs(value) > double(std::numeric_limits<float>::max())) return false;

            out = float(value);
            return true;
        }

        // OBJ indices are 1-based or negative from the end. Returns -1 when absent, -2 when invalid.
        int resolve(std::string_view text, size_t count){
            if(text.empty()) return -1;

            const std::string copy(text);
            char* end = nullptr;
            const long value = std::strtol(copy.c_str(), &end, 10);

            if(end == copy.c_str()) return -2;

            const long index = value > 0 ? value - 1 : long(count) + value;
            return index >= 0 && size_t(index) < count ? int(index) : -2;
        }

        uint32_t colorOf(float r, float g, float b){
            auto channel = [](float v){ return uint32_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255)); };
            return channel(r) << 16 | channel(g) << 8 | channel(b);
        }

        std::string sanitize(std::string name){
            for(char& c : name)
                if(c == '.' || c == ':' || c == '@' || c == '/' || c == '"' || c == '%' || uint8_t(c) < 32) c = '_';

            return name.empty() ? std::string("Mesh") : name.substr(0, 80);
        }

    }

    bool importObj(std::string_view obj, std::string_view mtl, const ObjImportOptions& options,
                    std::vector<ObjPart>& parts, std::vector<ObjMaterial>& materials, std::string& error){
        parts.clear();
        materials.clear();
        error.clear();

        if(!std::isfinite(options.scale) || options.scale <= 0){ error = "Invalid import scale."; return false; }

        for(size_t pos = 0; pos <= mtl.size();){
            size_t end = mtl.find('\n', pos);

            if(end == std::string_view::npos) end = mtl.size();

            const auto line = trim(mtl.substr(pos, end - pos));
            pos = end + 1;

            if(line.empty() || line[0] == '#') continue;

            const auto f = fields(line);

            if(f[0] == "newmtl" && f.size() > 1){
                materials.push_back({});
                materials.back().name = std::string(trim(line.substr(6)));
            } else if(materials.empty()){
                continue;
            } else if(f[0] == "Kd" && f.size() >= 4){
                float r, g, b;

                if(number(f[1], r) && number(f[2], g) && number(f[3], b)) materials.back().color = colorOf(r, g, b);
            } else if(f[0] == "map_Kd" && f.size() > 1){
                //options such as -s come first
                materials.back().texture = std::string(f.back());
                const auto rest = trim(line.substr(6));

                if(rest.find(" -") == std::string_view::npos && rest.front() != '-') materials.back().texture = std::string(rest);
            } else if((f[0] == "d" || f[0] == "Tr") && f.size() > 1){
                float a;

                if(number(f[1], a)) materials.back().alpha = std::clamp(f[0] == "d" ? a : 1 - a, 0.0f, 1.0f);
            } else if(f[0] == "Ns" && f.size() > 1){
                number(f[1], materials.back().shininess);
            }
        }

        std::vector<Vec3> positions, normals;
        std::vector<std::pair<float, float>> uvs;
        std::string object = "Mesh", material;
        std::map<std::pair<std::string, std::string>, size_t> partIndex;
        std::vector<std::map<std::tuple<int, int, int, int>, uint16_t>> lookups;
        //each one reverses the winding
        const bool swap = options.mirror_x != options.flip_faces;
        size_t faceNumber = 0, lineNumber = 0;

        for(size_t pos = 0; pos <= obj.size();){
            size_t end = obj.find('\n', pos);

            if(end == std::string_view::npos) end = obj.size();

            const auto line = trim(obj.substr(pos, end - pos));
            pos = end + 1;
            ++lineNumber;

            if(line.empty() || line[0] == '#') continue;

            const auto f = fields(line);
            const auto bad = [&](const char* what){
                error = "OBJ line " + std::to_string(lineNumber) + ": " + what;
                return false;
            };

            if(f[0] == "v"){
                Vec3 p;

                if(f.size() < 4 || !number(f[1], p.x) || !number(f[2], p.y) || !number(f[3], p.z)) return bad("invalid vertex.");

                p = p * options.scale;

                if(options.mirror_x) p.x = -p.x;

                positions.push_back(p);
            } else if(f[0] == "vt"){
                float u = 0, v = 0;

                if(f.size() < 2 || !number(f[1], u) || (f.size() > 2 && !number(f[2], v))) return bad("invalid UV coordinate.");

                //OBJ V grows upwards, Jet rows downwards
                uvs.push_back({u, options.flip_v ? v : 1 - v});
            } else if(f[0] == "vn"){
                Vec3 n;

                if(f.size() < 4 || !number(f[1], n.x) || !number(f[2], n.y) || !number(f[3], n.z)) return bad("invalid normal.");

                if(options.mirror_x) n.x = -n.x;

                if(options.flip_faces) n = -n;

                normals.push_back(n);
            } else if(f[0] == "o" || f[0] == "g"){
                object = f.size() > 1 ? std::string(trim(line.substr(1))) : "Mesh";
            } else if(f[0] == "usemtl"){
                material = f.size() > 1 ? std::string(trim(line.substr(6))) : "";
            } else if(f[0] == "f"){
                if(f.size() < 4) return bad("face with fewer than 3 vertices.");

                struct Corner{ int v, t, n; };
                std::vector<Corner> corners;

                for(size_t k = 1; k < f.size(); ++k){
                    const auto token = f[k];
                    const size_t a = token.find('/');
                    const size_t b = a == std::string_view::npos ? std::string_view::npos : token.find('/', a + 1);
                    Corner c{resolve(token.substr(0, a), positions.size()), -1, -1};

                    if(a != std::string_view::npos) c.t = resolve(token.substr(a + 1, b == std::string_view::npos ? std::string_view::npos : b - a - 1), uvs.size());

                    if(b != std::string_view::npos) c.n = resolve(token.substr(b + 1), normals.size());

                    if(c.v < 0 || c.t == -2 || c.n == -2) return bad("invalid face index.");

                    corners.push_back(c);
                }

                const auto key = std::make_pair(object, material);
                auto found = partIndex.find(key);

                if(found == partIndex.end()){
                    found = partIndex.emplace(key, parts.size()).first;
                    parts.push_back({});
                    parts.back().object = object;
                    parts.back().material = material;
                    lookups.emplace_back();
                }

                ObjPart& part = parts[found->second];
                auto& lookup = lookups[found->second];
                //faces without normals get a flat normal (their vertices are not shared).
                const Vec3 a = positions[size_t(corners[0].v)], b = positions[size_t(corners[1].v)], c = positions[size_t(corners[2].v)];
                Vec3 flat = (b - a).cross(c - a).normalized();

                if(swap) flat = -flat;

                ++faceNumber;
                std::vector<uint16_t> ids;

                for(const auto& corner : corners){
                    const int face = corner.n < 0 ? int(faceNumber) : -1;
                    const auto vertexKey = std::make_tuple(corner.v, corner.t, corner.n, face);
                    auto hit = lookup.find(vertexKey);

                    if(hit == lookup.end()){
                        if(part.mesh.vertices.size() >= MaxMeshVertices) return bad("part with more than 65535 vertices: split it in the 3D modelling program.");

                        MeshVertex vertex;
                        vertex.position = positions[size_t(corner.v)];
                        vertex.normal = corner.n >= 0 ? normals[size_t(corner.n)] : flat;

                        if(corner.t >= 0){ vertex.u = uvs[size_t(corner.t)].first; vertex.v = uvs[size_t(corner.t)].second; }
                        hit = lookup.emplace(vertexKey, uint16_t(part.mesh.vertices.size())).first;
                        part.mesh.vertices.push_back(vertex);
                    }

                    ids.push_back(hit->second);
                }

                for(size_t k = 1; k + 1 < ids.size(); ++k){
                    if(swap) part.mesh.indices.insert(part.mesh.indices.end(), {ids[0], ids[k + 1], ids[k]});
                    else part.mesh.indices.insert(part.mesh.indices.end(), {ids[0], ids[k], ids[k + 1]});
                }
            }
        }

        if(parts.empty()){ error = "The OBJ file contains no faces."; return false; }
        //unique node names: the object, plus the material when an object has several.
        std::map<std::string, int> perObject;

        for(const auto& p : parts) ++perObject[p.object];

        std::map<std::string, int> used;

        for(auto& p : parts){
            std::string name = sanitize(perObject[p.object] > 1 && !p.material.empty() ? p.object + "_" + p.material : p.object);
            const int n = used[name]++;

            if(n) name += std::to_string(n + 1);

            p.name = name;
        }

        if(options.reduce < 100) for(auto& p : parts) reduceMesh(p.mesh, std::max<uint32_t>(options.reduce, 5));

        if(options.generate_lods) for(auto& p : parts) generateLods(p.mesh);

        return true;
    }

    // meshoptimizer's simplifier keeps the shape and the texture seams. A model made of many separate pieces (decorations)
    // stops shrinking early: then seams may be crossed, and only if that is not enough the smallest pieces are dropped.
    // Its sloppy simplifier is not used: it merges pieces and their texture coordinates, so colours come out wrong.
    void reduceMesh(MeshAsset& mesh, uint32_t percent){
        const size_t target = std::max<size_t>(3, mesh.indices.size() * percent / 100 / 3 * 3);

        if(target >= mesh.indices.size()) return;

        const size_t count = mesh.vertices.size();
        std::vector<float> positions(count * 3), attributes(count * 5);

        for(size_t i = 0; i < count; ++i){
            const auto& v = mesh.vertices[i];
            positions[i * 3] = v.position.x; positions[i * 3 + 1] = v.position.y; positions[i * 3 + 2] = v.position.z;
            const float a[5] = {v.normal.x, v.normal.y, v.normal.z, v.u, v.v};
            std::copy(a, a + 5, &attributes[i * 5]);
        }

        const float weights[5] = {0.5f, 0.5f, 0.5f, 1, 1};
        const std::vector<unsigned> source(mesh.indices.begin(), mesh.indices.end());
        std::vector<unsigned> kept(source.size());
        float error = 0;
        size_t got = source.size();

        for(unsigned options : {0u, unsigned(meshopt_SimplifyPermissive), unsigned(meshopt_SimplifyPermissive | meshopt_SimplifyPrune)}){
            got = meshopt_simplifyWithAttributes(kept.data(), source.data(), source.size(), positions.data(), count, sizeof(float) * 3,
                attributes.data(), sizeof(float) * 5, weights, 5, nullptr, target, 1, options, &error);

            if(got <= target + target / 10) break;
        }

        if(got < 3) return;

        //only the vertices the triangles still use
        std::vector<int32_t> remap(count, -1);
        std::vector<MeshVertex> vertices;
        std::vector<uint16_t> indices;

        for(size_t i = 0; i < got; ++i){
            if(remap[kept[i]] < 0){
                remap[kept[i]] = int32_t(vertices.size());
                vertices.push_back(mesh.vertices[kept[i]]);
            }

            indices.push_back(uint16_t(remap[kept[i]]));
        }

        mesh.vertices = std::move(vertices);
        mesh.indices = std::move(indices);
    }

    void generateLods(MeshAsset& mesh){
        mesh.lods.clear();
        const size_t count = mesh.vertices.size();

        if(mesh.indices.size() < 3 * 64) return;

        //normals and UVs weigh in, so seams and shading stay where they are
        std::vector<float> positions(count * 3), attributes(count * 5);

        for(size_t i = 0; i < count; ++i){
            const auto& v = mesh.vertices[i];
            positions[i * 3] = v.position.x; positions[i * 3 + 1] = v.position.y; positions[i * 3 + 2] = v.position.z;
            const float a[5] = {v.normal.x, v.normal.y, v.normal.z, v.u, v.v};
            std::copy(a, a + 5, &attributes[i * 5]);
        }

        const float weights[5] = {0.5f, 0.5f, 0.5f, 1, 1};
        const float extent = meshopt_simplifyScale(positions.data(), count, sizeof(float) * 3);
        const std::vector<unsigned> source(mesh.indices.begin(), mesh.indices.end());
        std::vector<unsigned> target(source.size());
        size_t previous = source.size();

        for(size_t want = source.size() / 2; mesh.lods.size() < 3; want /= 2){
            float error = 0;
            const size_t got = meshopt_simplifyWithAttributes(target.data(), source.data(), source.size(), positions.data(), count,
                sizeof(float) * 3, attributes.data(), sizeof(float) * 5, weights, 5, nullptr, want / 3 * 3, 0.25f, 0, &error);

            //it stopped shrinking: the error would be too large for less
            if(got < 3 * 8 || got > previous * 3 / 4) break;

            MeshAsset::Lod lod;
            lod.indices.assign(target.begin(), target.begin() + std::ptrdiff_t(got));
            lod.error = error * extent;
            mesh.lods.push_back(std::move(lod));
            previous = got;
        }
    }

}
