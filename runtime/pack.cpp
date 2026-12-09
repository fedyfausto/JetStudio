#include "runtime.hpp"
#include "script_host.hpp"
#include <cstring>

// .jetpack: little endian, strings and byte blocks are u32 length + data. encode_pack defines the layout.
// Scripts travel as bytecode so devices only need the VM. Everything is validated again after decoding.
namespace jetstudio{
    namespace{
        constexpr uint32_t Magic = 0x5054454a, Version = 23;

        struct Writer{
            std::vector<uint8_t> out;
            void u8(uint8_t v){ out.push_back(v); }
            void u16(uint16_t v){ u8(uint8_t(v)); u8(uint8_t(v >> 8)); }
            void u32(uint32_t v){ for(int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i))); }
            void u64(uint64_t v){ u32(uint32_t(v)); u32(uint32_t(v >> 32)); }
            void f32(float f){ uint32_t v; std::memcpy(&v, &f, 4); u32(v); }
            void vec(Vec3 v){ f32(v.x); f32(v.y); f32(v.z); }
            void str(std::string_view s){ u32(uint32_t(s.size())); out.insert(out.end(), s.begin(), s.end()); }
            void bytes(const std::vector<uint8_t>& b){ u32(uint32_t(b.size())); out.insert(out.end(), b.begin(), b.end()); }
            bool value(const jetscript::Value& v){
                using jetscript::Type;
                u8(uint8_t(v.type()));

                switch(v.type()){
                    case Type::Nil: return true;
                    case Type::Bool: u8(v.asBool() ? 1 : 0); return true;
                    case Type::Int: u64(uint64_t(v.asInt())); return true;
                    case Type::Float: f32(v.asReal()); return true;
                    case Type::String: str(v.asString()); return true;
                    case Type::Vector3: { const auto x = v.asVector3(); f32(x.x); f32(x.y); f32(x.z); return true; }
                    case Type::Vector2: { const auto x = v.asVector2(); f32(x.x); f32(x.y); return true; }
                    case Type::Color: { const auto c = v.asColor(); f32(c.r); f32(c.g); f32(c.b); return true; }
                    case Type::Array:
                        u32(uint32_t(v.arraySize()));

                        for(size_t i = 0; i < v.arraySize(); ++i){
                            const auto item = v.arrayGet(i);

                            if(item.type() == Type::Array || item.type() == Type::Dictionary || item.type() == Type::Object || !value(item)) return false;
                        }

                        return true;
                    default: return false;
                }
            }
        };

        struct Reader{
            const uint8_t* p;
            size_t remaining;
            bool ok = true;
            // the package's format: 18 has no post-processing fields
            uint32_t version = Version;
            bool take(size_t n){
                if(!ok || remaining < n){ ok = false; return false; }
                return true;
            }
            uint8_t u8(){ if(!take(1)) return 0; const uint8_t v = *p; ++p; --remaining; return v; }
            uint16_t u16(){ const uint16_t a = u8(); return uint16_t(a | uint16_t(u8()) << 8); }
            uint32_t u32(){
                if(!take(4)) return 0;

                const uint32_t v = uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
                p += 4; remaining -= 4; return v;
            }
            uint64_t u64(){ const uint64_t low = u32(); return low | uint64_t(u32()) << 32; }
            float f32(){ const uint32_t v = u32(); float f; std::memcpy(&f, &v, 4); return f; }
            Vec3 vec(){ const float x = f32(), y = f32(); return {x, y, f32()}; }
            std::string str(size_t limit){
                const uint32_t n = u32();

                if(n > limit || !take(n)){ ok = false; return {}; }
                std::string s(reinterpret_cast<const char*>(p), n);
                p += n; remaining -= n;
                return s;
            }
            std::vector<uint8_t> bytes(size_t limit){
                const uint32_t n = u32();

                if(n > limit || !take(n)){ ok = false; return {}; }
                std::vector<uint8_t> b(p, p + n);
                p += n; remaining -= n;
                return b;
            }
            jetscript::Value value(bool nested = false){
                using jetscript::Type;
                const auto type = Type(u8());

                switch(type){
                    case Type::Nil: return {};
                    case Type::Bool: { const uint8_t b = u8(); if(b > 1) ok = false; return jetscript::Value(b == 1); }
                    case Type::Int: return jetscript::Value(jetscript::Int(u64()));
                    case Type::Float: return jetscript::Value(f32());
                    case Type::String: return jetscript::Value(str(4096));
                    case Type::Vector3: { const auto v = vec(); return jetscript::Value(jetscript::Vector3{v.x, v.y, v.z}); }
                    case Type::Vector2: { const float x = f32(); return jetscript::Value(jetscript::Vector2{x, f32()}); }
                    case Type::Color: { const auto v = vec(); return jetscript::Value(jetscript::Color{v.x, v.y, v.z}); }
                    case Type::Array:{
                        const uint32_t n = u32();

                        if(nested || n > 64){ ok = false; return {}; }
                        auto array = jetscript::Value::newArray();

                        for(uint32_t i = 0; i < n && ok; ++i) array.arrayPush(value(true));

                        return array;
                    }
                    default: ok = false; return {};
                }
            }
        };
    }

#ifndef JETSCRIPT_NO_COMPILER
    std::vector<uint8_t> encode_pack(const Description& d, std::string& error){
        if(!validate(d, error)) return {};

        Writer w;
        w.u32(Magic); w.u32(Version);
        w.str(d.name);
        w.u16(uint16_t(d.width)); w.u16(uint16_t(d.height));
        //the Input Map, early so tools can read it
        w.u8(uint8_t(d.actions.size()));

        for(const auto& action : d.actions){
            w.str(action.name);
            w.u8(uint8_t(action.keys.size()));

            for(const auto& key : action.keys) w.str(key);
        }

        w.u32(uint32_t(d.scripts.size()));
        ScriptHost host;
        std::vector<std::string> autoloadNames;

        for(const auto& a : d.autoloads) autoloadNames.push_back(a.name);

        host.set_autoloads(std::move(autoloadNames));

        for(const auto& s : d.scripts){
            w.str(s.path);

            if(!s.bytecode.empty()){ w.bytes(s.bytecode); continue; }
            const auto compiled = jetscript::compile(s.source, s.path, host);

            if(!compiled.script){
                const auto& e = compiled.errors.front();
                error = s.path + ":" + std::to_string(e.line) + ": " + e.message;
                return {};
            }

            w.bytes(jetscript::saveBytecode(*compiled.script));
        }

        w.u32(uint32_t(d.textures.size()));

        for(const auto& t : d.textures){
            //bit 0 colour key, bits 1-7 palette cycling speed
            w.str(t.path); w.u16(t.width); w.u16(t.height); w.u8(uint8_t((t.has_alpha ? 1 : 0) | (t.palette_fps << 1))); w.u16(t.alphaColor);
            w.u16(uint16_t(t.palette.size()));

            for(uint16_t c : t.palette) w.u16(c);

            if(t.palette.empty()) for(uint16_t c : t.pixels) w.u16(c);
            else w.out.insert(w.out.end(), t.indexData(), t.indexData() + size_t(t.width) * t.height);
        }

        w.u32(uint32_t(d.meshes.size()));

        for(const auto& m : d.meshes){
            w.str(m.path);
            w.u32(uint32_t(m.vertices.size()));

            for(const auto& v : m.vertices){ w.vec(v.position); w.vec(v.normal); w.f32(v.u); w.f32(v.v); }
            w.u32(uint32_t(m.indices.size()));

            for(uint16_t i : m.indices) w.u16(i);

            //version 21: generated LODs
            w.u8(uint8_t(m.lods.size()));

            for(const auto& lod : m.lods){
                w.f32(lod.error);
                w.u32(uint32_t(lod.indices.size()));

                for(uint16_t i : lod.indices) w.u16(i);
            }
        }

        //version 22: skeletons of imported glTF models and their animations
        w.u32(uint32_t(d.skeletons.size()));

        for(const auto& s : d.skeletons){
            w.str(s.path);
            w.u16(uint16_t(s.bones.size()));

            for(const auto& b : s.bones){
                w.str(b.name); w.u16(uint16_t(b.parent)); w.vec(b.position); w.vec(b.scale);
                w.f32(b.rotation.x); w.f32(b.rotation.y); w.f32(b.rotation.z); w.f32(b.rotation.w);
            }

            w.u16(uint16_t(s.clips.size()));

            for(const auto& c : s.clips){
                w.str(c.name); w.f32(c.length); w.u16(uint16_t(c.channels.size()));

                for(const auto& ch : c.channels){
                    w.u16(ch.bone); w.u8(uint8_t(ch.kind | (ch.step ? 4 : 0))); w.u32(uint32_t(ch.times.size()));

                    for(float t : ch.times) w.f32(t);

                    for(float v : ch.values) w.f32(v);
                }
            }
        }

        auto writeNodes = [&](const std::vector<NodeDesc>& nodes, const std::vector<SceneConnection>& connections){
            w.u32(uint32_t(nodes.size()));

            for(const auto& n : nodes){
                w.u32(n.id); w.u32(uint32_t(n.parent)); w.u8(uint8_t(n.type)); w.str(n.name);
                w.vec(n.position); w.vec(n.rotation); w.vec(n.scale); w.u8(n.visible ? 1 : 0);
                w.u8(uint8_t(n.shape)); w.u32(n.color); w.u8(uint8_t(n.shading)); w.u16(n.segments);
                w.f32(n.more().fov); w.f32(n.more().near); w.f32(n.more().far); w.u8(n.more().current ? 1 : 0);
                w.u32(n.more().light_color); w.f32(n.more().energy); w.u32(n.more().background); w.u32(n.more().ambient);
                w.u32(uint32_t(n.texture)); w.f32(n.uv_scale[0]); w.f32(n.uv_scale[1]); w.f32(n.uv_offset[0]); w.f32(n.uv_offset[1]);
                w.u8(uint8_t((n.bilinear ? 1 : 0) | (n.repeat ? 2 : 0) | (n.perspective ? 4 : 0) | (n.billboard ? 8 : 0) | (n.reflection ? 16 : 0)
                             | (n.black_border ? 32 : 0) | (n.water_far_edge ? 64 : 0)));
                w.f32(n.alpha); w.f32(n.specular); w.u8(n.shininess); w.u8(uint8_t(n.cull)); w.u8(uint8_t(n.draw_order));
                w.u8(uint8_t(n.more().background_mode)); w.u32(n.more().skyTop); w.u32(n.more().skyHorizon); w.u32(n.more().groundHorizon); w.u32(n.more().groundBottom);
                w.u32(uint32_t(n.more().sky_texture));
                w.f32(n.diffuse); w.u32(uint32_t(n.mesh)); w.str(n.more().text); w.vec(n.more().size); w.u8(n.more().text_scale);
                w.u8(uint8_t(n.more().collision)); w.vec(n.more().boxSize); w.f32(n.more().radius); w.f32(n.more().height);
                w.u8(uint8_t((n.more().disabled ? 1 : 0) | (n.more().freeze ? 2 : 0) | (n.more().monitoring ? 4 : 0) | (n.more().oneWay ? 8 : 0)));
                w.u32(n.more().collision_layer); w.u32(n.more().collision_mask);
                w.f32(n.more().mass); w.f32(n.more().gravity_scale); w.f32(n.more().linear_damp); w.f32(n.more().angular_damp); w.f32(n.more().friction); w.f32(n.more().bounce);
                w.vec(n.more().linear_velocity); w.vec(n.more().angular_velocity); w.f32(n.more().floor_max_angle);
                w.u8(uint8_t((n.more().emitting ? 1 : 0) | (n.more().one_shot ? 2 : 0) | (n.more().additive ? 4 : 0) | (n.more().no_depth_test ? 8 : 0))); w.u16(n.more().amount);
                w.f32(n.more().lifetime); w.f32(n.more().lifetime_randomness); w.f32(n.more().explosiveness); w.vec(n.more().direction); w.f32(n.more().spread);
                w.f32(n.more().velocityMin); w.f32(n.more().velocityMax); w.f32(n.more().damping_min); w.f32(n.more().damping_max); w.vec(n.more().gravity);
                w.u8(uint8_t(n.more().particle_style)); w.u8(uint8_t(n.more().emission_shape)); w.f32(n.more().emissionRadius); w.vec(n.more().emissionBox);
                w.u32(n.more().color_end); w.f32(n.more().puff_size); w.f32(n.more().puff_size_end);
                w.u16(n.hframes); w.u16(n.vframes); w.u16(n.frame); w.u8(uint8_t((n.flip_h ? 1 : 0) | (n.flip_v ? 2 : 0) | (n.mirror_h ? 4 : 0) | (n.mirror_v ? 8 : 0) | uint8_t(n.blend_mode) << 4));
                w.f32(n.pixel_size);
                w.u16(uint16_t(n.z_index)); w.u8(n.centered ? 1 : 0); w.f32(n.offset[0]); w.f32(n.offset[1]);
                w.str(n.more().animations); w.str(n.more().animation); w.f32(n.more().speed_scale); w.u8(n.more().autoplay ? 1 : 0);
                w.f32(n.more().zoom[0]); w.f32(n.more().zoom[1]);
                w.u16(n.visibility_begin); w.u16(n.visibility_begin_margin); w.u16(n.visibility_end); w.u16(n.visibility_end_margin);
                w.u8(uint8_t((n.visibility_fade ? 1 : 0) | (n.more().fog_enabled ? 2 : 0) | (n.more().lens_flare ? 4 : 0)));
                w.f32(n.more().fog_begin); w.f32(n.more().fog_end);
                const auto& e = n.more();
                w.u8(uint8_t((e.crt ? 1 : 0) | (e.cel_shading ? 2 : 0) | (e.fxaa ? 4 : 0) | (e.bloom ? 8 : 0) | (e.pixelate ? 16 : 0)
                             | (e.chromatic ? 32 : 0) | (e.motion_blur ? 64 : 0)));
                w.u8(e.crt_intensity); w.u8(e.cel_bits);
                //version 21
                w.u8(n.lod_bias); w.u8(e.subdivide[0]); w.u8(e.subdivide[1]); w.u8(e.water_at_point ? 1 : 0); w.vec(e.water_point);
                //version 22
                w.u16(uint16_t(e.skeleton)); w.str(e.bone_name); w.str(e.library); w.f32(e.default_blend);
                //version 23: TileMapLayer
                w.u16(e.tile_size[0]); w.u16(e.tile_size[1]); w.u16(uint16_t(e.cellsX)); w.u16(uint16_t(e.cellsY));
                w.u16(e.cells ? e.cellsW : 0); w.u16(e.cells ? e.cellsH : 0);

                if(e.cells) for(uint16_t c : *e.cells) w.u16(c);

                w.u8(e.collision_enabled ? 1 : 0); w.u16(uint16_t(e.tileCollision.size()));
                w.out.insert(w.out.end(), e.tileCollision.begin(), e.tileCollision.end());
                //AnimationPlayer
                w.u16(uint16_t(n.more().playerAnimations.size()));

                for(const auto& a : n.more().playerAnimations){
                    w.str(a.name); w.f32(a.length); w.u8(a.loop); w.u16(uint16_t(a.skeleton)); w.u16(uint16_t(a.clip));
                    w.u16(uint16_t(a.tracks.size()));

                    for(const auto& t : a.tracks){
                        w.str(t.path); w.str(t.property); w.u8(t.interpolation); w.u32(uint32_t(t.keys.size()));

                        for(const auto& k : t.keys){
                            w.f32(k.time); w.f32(k.transition);

                            if(!w.value(k.value)){ error = "Animation value not exportable in " + n.name + "."; return false; }
                            w.str(k.method); w.u8(uint8_t(k.args.size()));

                            for(const auto& arg : k.args)
                                if(!w.value(arg)){ error = "Animation call argument not exportable in " + n.name + "."; return false; }
                        }
                    }
                }

                w.u32(uint32_t(n.script));
                w.u32(uint32_t(n.overrides.size()));

                for(const auto& o : n.overrides){
                    w.str(o.name);

                    if(!w.value(o.value)){ error = "Value not exportable in " + n.name + "." + o.name; return false; }
                }
            }

            w.u32(uint32_t(connections.size()));

            for(const auto& c : connections){
                w.u32(uint32_t(c.from)); w.u32(uint32_t(c.to)); w.str(c.signal); w.str(c.method); w.u32(c.flags);
            }

            return true;
        };

        w.str(d.path);

        if(!writeNodes(d.nodes, d.connections)) return {};

        w.u32(uint32_t(d.scenes.size()));

        for(const auto& scene : d.scenes){
            w.str(scene.path);

            if(!writeNodes(scene.nodes, scene.connections)) return {};
        }

        w.u8(uint8_t(d.autoloads.size()));

        for(const auto& a : d.autoloads){
            w.str(a.name);
            w.u32(uint32_t(a.script));
        }

        return w.out;
    }
#endif

    static bool readNodes(Reader& r, std::vector<NodeDesc>& nodes, std::vector<SceneConnection>& connections, std::string& error){
        const uint32_t count = r.u32();

        if(count > MaxNodes){ error = "Too many nodes in the package."; return false; }
        //no doubling: a whole scene's nodes at once
        nodes.reserve(count);

        for(uint32_t i = 0; i < count && r.ok; ++i){
            NodeDesc n;
            //kept only by the node types that use it
            NodeExtras e;
            n.id = r.u32(); n.parent = int32_t(r.u32());
            const uint8_t type = r.u8();
            n.name = r.str(256);
            n.position = r.vec(); n.rotation = r.vec(); n.scale = r.vec();
            const uint8_t visible = r.u8();
            const uint8_t shape = r.u8();
            n.color = r.u32();
            const uint8_t shading = r.u8();
            n.segments = r.u16();
            e.fov = r.f32(); e.near = r.f32(); e.far = r.f32();
            const uint8_t current = r.u8();
            e.light_color = r.u32(); e.energy = r.f32(); e.background = r.u32(); e.ambient = r.u32();
            n.texture = int32_t(r.u32()); n.uv_scale[0] = r.f32(); n.uv_scale[1] = r.f32(); n.uv_offset[0] = r.f32(); n.uv_offset[1] = r.f32();
            const uint8_t flags = r.u8();
            n.bilinear = flags & 1; n.repeat = (flags & 2) != 0; n.perspective = (flags & 4) != 0; n.billboard = (flags & 8) != 0;
            n.alpha = r.f32(); n.specular = r.f32(); n.shininess = r.u8();
            const uint8_t cull = r.u8(), draw_order = r.u8(), background = r.u8();
            e.skyTop = r.u32(); e.skyHorizon = r.u32(); e.groundHorizon = r.u32(); e.groundBottom = r.u32();
            e.sky_texture = int32_t(r.u32());
            n.diffuse = r.f32(); n.mesh = int32_t(r.u32()); e.text = r.str(MaxText); e.size = r.vec(); e.text_scale = r.u8();
            const uint8_t collision = r.u8();
            e.boxSize = r.vec(); e.radius = r.f32(); e.height = r.f32();
            const uint8_t physicsFlags = r.u8();
            e.disabled = physicsFlags & 1; e.freeze = (physicsFlags & 2) != 0; e.monitoring = (physicsFlags & 4) != 0;
            e.oneWay = (physicsFlags & 8) != 0;
            e.collision_layer = r.u32(); e.collision_mask = r.u32();
            e.mass = r.f32(); e.gravity_scale = r.f32(); e.linear_damp = r.f32(); e.angular_damp = r.f32(); e.friction = r.f32(); e.bounce = r.f32();
            e.linear_velocity = r.vec(); e.angular_velocity = r.vec(); e.floor_max_angle = r.f32();

            if(collision > uint8_t(CollisionKind::Capsule) || physicsFlags > 15) r.ok = false;

            e.collision = CollisionKind(collision);
            const uint8_t particleFlags = r.u8();
            e.emitting = particleFlags & 1; e.one_shot = (particleFlags & 2) != 0; e.additive = (particleFlags & 4) != 0;
            e.no_depth_test = (particleFlags & 8) != 0;
            e.amount = r.u16();
            e.lifetime = r.f32(); e.lifetime_randomness = r.f32(); e.explosiveness = r.f32(); e.direction = r.vec(); e.spread = r.f32();
            e.velocityMin = r.f32(); e.velocityMax = r.f32(); e.damping_min = r.f32(); e.damping_max = r.f32(); e.gravity = r.vec();
            const uint8_t style = r.u8(), emission = r.u8();
            e.emissionRadius = r.f32(); e.emissionBox = r.vec();
            e.color_end = r.u32(); e.puff_size = r.f32(); e.puff_size_end = r.f32();

            if(particleFlags > 15 || style > uint8_t(ParticleStyle::Puff) || emission > uint8_t(EmissionShape::Box)) r.ok = false;

            e.particle_style = ParticleStyle(style); e.emission_shape = EmissionShape(emission);
            n.reflection = (flags & 16) != 0; n.black_border = (flags & 32) != 0; n.water_far_edge = (flags & 64) != 0;
            n.hframes = r.u16(); n.vframes = r.u16(); n.frame = r.u16();
            const uint8_t spriteFlags = r.u8();
            //version 20: mirroring (bits 2-3) and the 2D blend mode (bits 4-5)
            n.flip_h = spriteFlags & 1; n.flip_v = (spriteFlags & 2) != 0; n.mirror_h = (spriteFlags & 4) != 0; n.mirror_v = (spriteFlags & 8) != 0;
            n.blend_mode = CanvasBlend((spriteFlags >> 4) & 3);
            n.pixel_size = r.f32();

            if(spriteFlags > 63) r.ok = false;

            n.z_index = int16_t(r.u16());
            const uint8_t centered = r.u8();
            n.centered = centered == 1;
            n.offset[0] = r.f32(); n.offset[1] = r.f32();
            e.animations = r.str(MaxText); e.animation = r.str(256); e.speed_scale = r.f32();
            const uint8_t autoplay = r.u8();
            e.autoplay = autoplay == 1;
            e.zoom[0] = r.f32(); e.zoom[1] = r.f32();
            n.visibility_begin = r.u16(); n.visibility_begin_margin = r.u16(); n.visibility_end = r.u16(); n.visibility_end_margin = r.u16();
            const uint8_t rangeFlags = r.u8();
            n.visibility_fade = rangeFlags & 1; e.fog_enabled = (rangeFlags & 2) != 0; e.lens_flare = (rangeFlags & 4) != 0;
            e.fog_begin = r.f32(); e.fog_end = r.f32();
            uint8_t postFlags = 0;

            if(r.version >= 19){
                postFlags = r.u8();
                e.crt_intensity = r.u8(); e.cel_bits = r.u8();
            }

            if(r.version >= 21){
                n.lod_bias = r.u8(); e.subdivide[0] = r.u8(); e.subdivide[1] = r.u8();
                const uint8_t atPoint = r.u8();
                e.water_at_point = atPoint == 1;
                e.water_point = r.vec();

                if(atPoint > 1 || n.lod_bias == 0 || !e.water_point.finite()) r.ok = false;
            }

            if(r.version >= 22){
                e.skeleton = int16_t(r.u16()); e.bone_name = r.str(80); e.library = r.str(512); e.default_blend = r.f32();
            }

            if(r.version >= 23){
                e.tile_size[0] = r.u16(); e.tile_size[1] = r.u16(); e.cellsX = int16_t(r.u16()); e.cellsY = int16_t(r.u16());
                e.cellsW = r.u16(); e.cellsH = r.u16();
                const size_t cells = size_t(e.cellsW) * e.cellsH;

                if(e.cellsW > MaxTileSide || e.cellsH > MaxTileSide || cells > size_t(MaxTileCells) || !r.take(cells * 2)) r.ok = false;
                else if(cells){
                    auto grid = std::make_shared<TileCells>(cells);

                    for(auto& c : *grid) c = r.u16();

                    e.cells = std::move(grid);
                }

                const uint8_t enabled = r.u8();
                const uint16_t kinds = r.u16();
                e.collision_enabled = enabled == 1;

                if(enabled > 1 || kinds > TileIndexMask + 1 || !r.take(kinds)) r.ok = false;
                else{
                    e.tileCollision.assign(r.p, r.p + kinds);
                    r.p += kinds;
                    r.remaining -= kinds;
                }
            }

            e.crt = postFlags & 1; e.cel_shading = (postFlags & 2) != 0; e.fxaa = (postFlags & 4) != 0; e.bloom = (postFlags & 8) != 0;
            e.pixelate = (postFlags & 16) != 0; e.chromatic = (postFlags & 32) != 0; e.motion_blur = (postFlags & 64) != 0;

            if(postFlags > 127 || e.cel_bits < 3 || e.cel_bits > 6) r.ok = false;

            if(centered > 1 || autoplay > 1 || rangeFlags > 7) r.ok = false;

            const uint16_t animations = r.u16();

            if(animations > MaxAnimations) r.ok = false;

            for(uint16_t i = 0; i < animations && r.ok; ++i){
                Animation a;
                a.name = r.str(80); a.length = r.f32(); a.loop = r.u8();

                if(r.version >= 22){
                    a.skeleton = int16_t(r.u16()); a.clip = int16_t(r.u16());
                }

                const uint16_t tracks = r.u16();

                if(tracks > MaxTracks) r.ok = false;

                for(uint16_t t = 0; t < tracks && r.ok; ++t){
                    AnimationTrack track;
                    track.path = r.str(256); track.property = r.str(80); track.interpolation = r.u8();
                    const uint32_t keys = r.u32();

                    if(keys > MaxKeys) r.ok = false;

                    for(uint32_t k = 0; k < keys && r.ok; ++k){
                        AnimationKey key;
                        key.time = r.f32(); key.transition = r.f32(); key.value = r.value();
                        key.method = r.str(80);
                        const uint8_t args = r.u8();

                        if(args > 8) r.ok = false;

                        for(uint8_t i = 0; i < args && r.ok; ++i) key.args.push_back(r.value());

                        track.keys.push_back(std::move(key));
                    }

                    a.tracks.push_back(std::move(track));
                }

                e.playerAnimations.push_back(std::move(a));
            }

            n.script = int32_t(r.u32());
            const uint32_t overrides = r.u32();

            if(type > uint8_t(NodeType::TileMapLayer) || shape > uint8_t(Shape::Mesh) || shading > uint8_t(Shading::Multiply)
                || cull > uint8_t(CullMode::Disabled) || draw_order > uint8_t(DrawOrder::OnTop)
                || background > uint8_t(Background::Panorama) || flags > 127
                || visible > 1 || current > 1 || overrides > 256){ error = "Invalid node in the package."; return false; }
            n.type = NodeType(type); n.shape = Shape(shape); n.shading = Shading(shading);
            n.cull = CullMode(cull); n.draw_order = DrawOrder(draw_order); e.background_mode = Background(background);
            n.visible = visible == 1; e.current = current == 1;

            for(uint32_t j = 0; j < overrides && r.ok; ++j){
                ScriptOverride o;
                o.name = r.str(80);
                o.value = r.value();
                n.overrides.push_back(std::move(o));
            }

            //a MeshInstance3D keeps them only for a subdivided Plane or a water mirror point
            const bool meshExtras = n.type == NodeType::MeshInstance3D && (e.subdivide[0] || e.subdivide[1] || e.water_at_point);

            if(usesExtras(n.type) || meshExtras) n.extras() = std::move(e);

            nodes.push_back(std::move(n));
        }

        const uint32_t links = r.u32();

        if(links > MaxConnections){ error = "Too many signal connections in a scene."; return false; }
        connections.clear();
        connections.reserve(links);

        for(uint32_t i = 0; i < links && r.ok; ++i){
            SceneConnection c;
            c.from = int32_t(r.u32()); c.to = int32_t(r.u32());
            c.signal = r.str(80); c.method = r.str(80);
            c.flags = r.u32();
            connections.push_back(std::move(c));
        }

        return true;
    }

    bool decode_pack(const uint8_t* data, size_t size, Description& out, std::string& error, bool textures_in_place){
        error.clear();

        if(!data || size < 12){ error = "Truncated package."; return false; }
        Reader r{data, size};

        if(r.u32() != Magic){ error = "Not a JETP package."; return false; }

        r.version = r.u32();

        if(r.version < 18 || r.version > Version){
            error = "Unsupported JETP format (version " + std::to_string(r.version) + ", this Jet Studio reads 18 to 23): export the project again.";
            return false;
        }

        Description d;
        d.name = r.str(256);
        d.width = r.u16();
        d.height = r.u16();
        const uint8_t actions = r.u8();

        if(actions > MaxActions) r.ok = false;

        d.actions.clear();

        for(uint8_t i = 0; i < actions && r.ok; ++i){
            InputAction action;
            action.name = r.str(64);
            const uint8_t keys = r.u8();

            if(keys > MaxActionKeys) r.ok = false;

            for(uint8_t k = 0; k < keys && r.ok; ++k) action.keys.push_back(r.str(32));

            d.actions.push_back(std::move(action));
        }

        const uint32_t scripts = r.u32();

        if(scripts > MaxScripts){ error = "Too many scripts in the package."; return false; }

        for(uint32_t i = 0; i < scripts && r.ok; ++i){
            ScriptFile s;
            s.path = r.str(512);
            s.bytecode = r.bytes(MaxScriptBytes);

            if(s.bytecode.empty()) r.ok = false;

            d.scripts.push_back(std::move(s));
        }

        const uint32_t textures = r.u32();

        if(textures > MaxTextures){ error = "Too many textures in the package."; return false; }
        size_t textureBytes = 0;

        for(uint32_t i = 0; i < textures && r.ok; ++i){
            TextureAsset t;
            t.path = r.str(512);
            t.width = r.u16(); t.height = r.u16();
            const uint8_t alpha = r.u8();
            t.alphaColor = r.u16();
            const uint16_t colors = r.u16();
            const size_t count = size_t(t.width) * t.height;
            textureBytes += count * (colors ? 1 : 2);

            t.has_alpha = alpha & 1;
            t.palette_fps = uint8_t(alpha >> 1);

            if(colors > 256 || !t.width || !t.height || t.width > MaxTextureSide || t.height > MaxTextureSide || textureBytes > MaxTextureBytes
                || (t.palette_fps && (!colors || t.has_alpha))){ error = "Invalid texture in the package."; return false; }

            for(uint16_t k = 0; k < colors && r.ok; ++k) t.palette.push_back(r.u16());

            if(colors){
                if(!r.take(count)) break;

                if(textures_in_place) t.packedIndices = r.p;
                else t.indices.assign(r.p, r.p + count);
                r.p += count; r.remaining -= count;
            } else {
                t.pixels.resize(count);

                for(size_t k = 0; k < count && r.ok; ++k) t.pixels[k] = r.u16();
            }

            d.textures.push_back(std::move(t));
        }

        const uint32_t meshes = r.u32();

        if(meshes > MaxMeshAssets){ error = "Too many models in the package."; return false; }
        size_t totalVertices = 0;

        for(uint32_t i = 0; i < meshes && r.ok; ++i){
            MeshAsset m;
            m.path = r.str(512);
            const uint32_t vertices = r.u32();
            totalVertices += vertices;

            if(vertices > MaxMeshVertices || totalVertices > MaxSceneVertices){ error = "Invalid model in the package."; return false; }
            m.vertices.resize(vertices);

            for(auto& v : m.vertices){ v.position = r.vec(); v.normal = r.vec(); v.u = r.f32(); v.v = r.f32(); }
            const uint32_t indices = r.u32();

            if(indices > 6 * MaxMeshVertices){ error = "Invalid model in the package."; return false; }
            m.indices.resize(indices);

            for(auto& index : m.indices) index = r.u16();

            if(r.version >= 21){
                const uint8_t lods = r.u8();

                if(lods > 3){ error = "Invalid model in the package."; return false; }
                m.lods.resize(lods);

                for(auto& lod : m.lods){
                    lod.error = r.f32();
                    const uint32_t count = r.u32();

                    if(count > indices){ error = "Invalid model in the package."; return false; }
                    lod.indices.resize(count);

                    for(auto& index : lod.indices) index = r.u16();
                }
            }

            d.meshes.push_back(std::move(m));
        }

        if(r.version >= 22){
            const uint32_t skeletons = r.u32();

            if(skeletons > MaxSkeletons){ error = "Too many skeletons in the package."; return false; }

            for(uint32_t i = 0; i < skeletons && r.ok; ++i){
                SkeletonAsset s;
                s.path = r.str(512);
                const uint16_t bones = r.u16();

                if(bones > MaxBones){ error = "Invalid skeleton in the package."; return false; }

                s.bones.resize(bones);

                for(auto& b : s.bones){
                    b.name = r.str(80); b.parent = int16_t(r.u16()); b.position = r.vec(); b.scale = r.vec();
                    b.rotation.x = r.f32(); b.rotation.y = r.f32(); b.rotation.z = r.f32(); b.rotation.w = r.f32();
                }

                const uint16_t clips = r.u16();

                if(clips > MaxAnimations){ error = "Invalid skeleton in the package."; return false; }

                s.clips.resize(clips);

                for(auto& c : s.clips){
                    c.name = r.str(80); c.length = r.f32();
                    const uint16_t channels = r.u16();

                    if(channels > 3 * MaxBones){ error = "Invalid animation in the package."; return false; }

                    c.channels.resize(channels);

                    for(auto& ch : c.channels){
                        ch.bone = r.u16();
                        const uint8_t kind = r.u8();
                        ch.kind = kind & 3; ch.step = (kind & 4) != 0;
                        const uint32_t keys = r.u32();

                        if(keys > MaxKeys || ch.kind > 2 || kind > 7){ error = "Invalid animation in the package."; return false; }

                        ch.times.resize(keys);

                        for(auto& t : ch.times) t = r.f32();

                        ch.values.resize(size_t(keys) * (ch.kind == 1 ? 4 : 3));

                        for(auto& v : ch.values) v = r.f32();
                    }
                }

                d.skeletons.push_back(std::move(s));
            }
        }

        d.path = r.str(512);
        d.nodesOffset = uint32_t(r.p - data);

        if(!readNodes(r, d.nodes, d.connections, error)) return false;

        const uint32_t scenes = r.u32();

        if(scenes > MaxScenes){ error = "Too many scenes in the package."; return false; }

        for(uint32_t i = 0; i < scenes && r.ok; ++i){
            SceneDesc scene;
            scene.path = r.str(512);
            scene.offset = uint32_t(r.p - data);

            if(!readNodes(r, scene.nodes, scene.connections, error)) return false;

            d.scenes.push_back(std::move(scene));
        }

        const uint8_t autoloads = r.u8();

        if(autoloads > MaxAutoloads){ error = "Too many autoloads in the package."; return false; }

        for(uint8_t i = 0; i < autoloads && r.ok; ++i){
            Autoload a;
            a.name = r.str(64);
            a.script = int32_t(r.u32());
            d.autoloads.push_back(std::move(a));
        }

        if(!r.ok || r.remaining){ error = "Truncated package or trailing data."; return false; }

        if(!validate(d, error)) return false;

        out = std::move(d);
        return true;
    }


    bool packResolution(const uint8_t* data, size_t size, int& width, int& height){
        if(!data || size < 12) return false;

        Reader r{data, size};

        if(r.u32() != Magic) return false;

        const uint32_t version = r.u32();

        if(version < 18 || version > Version) return false;

        r.str(256);
        width = r.u16();
        height = r.u16();
        return r.ok;
    }

    bool decodeNodes(const uint8_t* data, size_t size, uint32_t offset, std::vector<NodeDesc>& nodes,
                      std::vector<SceneConnection>& connections, std::string& error){
        error.clear();
        nodes.clear();

        if(!data || size < 12 || offset >= size){ error = "Truncated package."; return false; }
        Reader r{data + offset, size - offset};
        //the scene's nodes follow the format in the header
        r.version = uint32_t(data[4]) | uint32_t(data[5]) << 8 | uint32_t(data[6]) << 16 | uint32_t(data[7]) << 24;

        if(!readNodes(r, nodes, connections, error)) return false;

        if(!r.ok){ error = "Truncated package."; return false; }
        return true;
    }

}
