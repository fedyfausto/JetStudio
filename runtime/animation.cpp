#include "runtime.hpp"
#include "script_host.hpp"
#include <cmath>

namespace jetstudio{
    namespace{
        using jetscript::Value;

        int findAnimation(const NodeExtras& e, std::string_view name){
            for(size_t i = 0; i < e.playerAnimations.size(); ++i)
                if(e.playerAnimations[i].name == name) return int(i);

            return -1;
        }

        // A clip's local bone poses at `time`: the rest pose, then its channels (STEP holds each key).
        void samplePose(const SkeletonAsset& asset, int clipIndex, float time, std::vector<Vec3>& position, std::vector<Quat>& rotation,
                        std::vector<Vec3>& scale){
            for(size_t b = 0; b < asset.bones.size(); ++b){
                position[b] = asset.bones[b].position;
                rotation[b] = asset.bones[b].rotation;
                scale[b] = asset.bones[b].scale;
            }

            if(clipIndex < 0 || size_t(clipIndex) >= asset.clips.size()) return;

            for(const auto& ch : asset.clips[size_t(clipIndex)].channels){
                const auto& times = ch.times;
                const size_t width = ch.kind == 1 ? 4 : 3;
                const size_t next = size_t(std::upper_bound(times.begin(), times.end(), time) - times.begin());
                const size_t k0 = next == 0 ? 0 : std::min(next - 1, times.size() - 1), k1 = std::min(next, times.size() - 1);
                const float span = times[k1] - times[k0];
                const float t = ch.step || k0 == k1 || span <= 0 ? 0 : std::clamp((time - times[k0]) / span, 0.0f, 1.0f);
                const float* v0 = &ch.values[k0 * width];
                const float* v1 = &ch.values[k1 * width];

                if(ch.kind == 1){
                    rotation[ch.bone] = Quat::slerp({v0[0], v0[1], v0[2], v0[3]}, {v1[0], v1[1], v1[2], v1[3]}, t);
                } else {
                    const Vec3 value = Vec3{v0[0], v0[1], v0[2]} * (1 - t) + Vec3{v1[0], v1[1], v1[2]} * t;
                    (ch.kind == 0 ? position : scale)[ch.bone] = value;
                }
            }
        }

        // Eased by the earlier key's curve.
        bool valueAt(const AnimationTrack& track, float time, Value& out){
            const auto& keys = track.keys;

            if(keys.empty()) return false;

            size_t next = 0;

            while(next < keys.size() && keys[next].time <= time) ++next;

            if(next == 0){ out = keys.front().value; return true; }

            if(next == keys.size()){ out = keys.back().value; return true; }
            const AnimationKey& a = keys[next - 1];
            const AnimationKey& b = keys[next];

            if(track.interpolation == 0 || b.time <= a.time){ out = a.value; return true; }
            out = interpolate(a.value, b.value, easeCurve((time - a.time) / (b.time - a.time), a.transition));
            return true;
        }
    }

    // Paths start from the player's parent, Godot's default root_node "..".
    int Runtime::animationTarget(const Live& player, const std::string& path) const{
        int current = player.parent;
        size_t start = 0;

        while(current >= 0 && start < path.size()){
            size_t end = path.find('/', start);

            if(end == std::string::npos) end = path.size();

            const std::string_view part = std::string_view(path).substr(start, end - start);

            if(part == ".."){
                current = nodes_[size_t(current)].parent;
            } else if(!part.empty() && part != "."){
                int found = -1;

                for(int child : nodes_[size_t(current)].children)
                    if(!nodes_[size_t(child)].freed && nodes_[size_t(child)].d.name == part) found = child;

                current = found;
            }

            start = end + 1;
        }

        return current >= 0 && !nodes_[size_t(current)].freed ? current : -1;
    }

    void Runtime::applyPlayer(const Live& n, const Animation& a, float time, const Animation* from, float fromTime, float weight){
        if(a.skeleton >= 0){
            poseSkeletons(n, a, time, from && from->skeleton == a.skeleton ? from : nullptr, fromTime, weight);
            return;
        }

        for(const auto& track : a.tracks){
            if(track.property.empty()) continue;

            Value value;
            const int target = animationTarget(n, track.path);

            if(target < 0 || !valueAt(track, time, value)) continue;

            //a crossfade starts from the same track of the previous animation
            if(from && weight < 1){
                for(const auto& old : from->tracks){
                    Value before;

                    if(old.path == track.path && old.property == track.property && valueAt(old, fromTime, before)){
                        value = interpolate(before, value, weight);
                        break;
                    }
                }
            }

            if(track.propertyId == -2){
                //"position:x" animates one component; a name the engine does not know may be a script variable.
                const size_t colon = track.property.find(':');
                const std::string name = track.property.substr(0, colon);

                if(colon != std::string::npos){
                    const char c = colon + 1 < track.property.size() ? track.property[colon + 1] : '?';
                    track.component = int8_t(c == 'x' || c == 'r' ? 0 : c == 'y' || c == 'g' ? 1 : c == 'z' || c == 'b' ? 2 : -1);
                }

                track.propertyId = host_->propertyId(name);
            }

            const uint32_t id = nodes_[size_t(target)].d.id;
            std::string error;

            if(track.propertyId < 0){
                vm_->setMember(id, track.property, value);
                continue;
            }

            if(track.component >= 0){
                Value whole;

                if(host_->getProperty(id, track.propertyId, whole, error) != jetscript::Status::Ok) continue;

                value = withComponent(whole, track.component, value.asReal());
            }

            host_->setProperty(id, track.propertyId, value, error);
        }
    }

    void Runtime::fireMethodKeys(const Live& n, const Animation& a, float from, float to){
        if(!playing_) return;

        const bool forwards = to >= from;

        for(const auto& track : a.tracks){
            if(!track.property.empty()) continue;

            const int target = animationTarget(n, track.path);

            if(target < 0) continue;

            for(const auto& key : track.keys){
                const bool passed = forwards ? key.time > from && key.time <= to : key.time < from && key.time >= to;

                if(passed && !key.method.empty())
                    deferred_.push_back({0, nullptr, Value::callable(nodes_[size_t(target)].d.id, key.method), key.args});
            }
        }
    }

    bool Runtime::playPlayer(Live& n, std::string_view name, float speed, bool from_end, float blend){
        auto& e = n.d.extras();
        int index = name.empty() ? e.playerCurrent : findAnimation(e, name);

        if(index < 0 && name.empty()) index = findAnimation(e, e.animation);

        if(index < 0) return false;

        const Animation& a = e.playerAnimations[size_t(index)];
        //the same animation resumes where it is, unless it had ended.
        const bool ended = !e.playing && (e.animTime >= a.length || e.animTime <= 0);
        const float fade = blend < 0 ? e.default_blend : blend;

        //Godot's blend: what was playing keeps going and fades out
        if(index != e.playerCurrent && e.playing && e.playerCurrent >= 0 && fade > 0){
            e.playerPrevious = e.playerCurrent;
            e.previousTime = e.animTime;
            e.blendTotal = e.blendLeft = fade;
        } else if(index != e.playerCurrent){
            e.playerPrevious = -1;
        }

        if(index != e.playerCurrent || ended || from_end){
            e.playerCurrent = int16_t(index);
            e.animTime = speed < 0 || from_end ? a.length : 0;
            e.playerFresh = true;
            deferSignal(n.d.id, "animation_started", {Value(a.name)});
        }

        e.playerSpeed = speed == 0 ? 1 : speed;
        e.playing = true;
        return true;
    }

    void Runtime::stopPlayer(Live& n, bool keepState){
        auto& e = n.d.extras();
        e.playing = false;
        e.animTime = 0;
        e.playerPrevious = -1;

        if(!keepState && e.playerCurrent >= 0) applyPlayer(n, e.playerAnimations[size_t(e.playerCurrent)], 0);
    }

    void Runtime::seekPlayer(Live& n, float time, bool update){
        auto& e = n.d.extras();

        if(e.playerCurrent < 0) return;

        const Animation& a = e.playerAnimations[size_t(e.playerCurrent)];
        e.animTime = std::clamp(time, 0.0f, a.length);
        e.playerFresh = false;

        if(update) applyPlayer(n, a, e.animTime);
    }

    void Runtime::advancePlayer(Live& n, float dt){
        auto& e = n.d.extras();

        if(e.playerCurrent < 0 || size_t(e.playerCurrent) >= e.playerAnimations.size()){
            e.playing = false;
            return;
        }

        const Animation& a = e.playerAnimations[size_t(e.playerCurrent)];
        const float length = std::max(a.length, 0.001f);
        float before = e.animTime;

        //keys at the very start fire too
        if(e.playerFresh) before += e.playerSpeed > 0 ? -0.0001f : 0.0001f;

        e.playerFresh = false;
        float now = before + dt * e.speed_scale * e.playerSpeed;
        bool finished = false;

        if(a.loop == 1){
            if(now > length){
                fireMethodKeys(n, a, before, length);
                before = -0.0001f;
                now = std::fmod(now, length);
            } else if(now < 0){
                fireMethodKeys(n, a, before, 0);
                before = length + 0.0001f;
                now = length + std::fmod(now, length);
            }
        } else if(a.loop == 2){
            if(now > length || now < 0){
                const float edge = now > length ? length : 0;
                fireMethodKeys(n, a, before, edge);
                before = edge;
                now = 2 * edge - now;
                e.playerSpeed = -e.playerSpeed;
            }
        } else if(now >= length || now <= 0){
            finished = (now >= length) == (e.playerSpeed > 0);
            now = std::clamp(now, 0.0f, length);
        }

        fireMethodKeys(n, a, before, now);
        e.animTime = std::clamp(now, 0.0f, length);
        const Animation* from = nullptr;
        float weight = 1;

        if(e.playerPrevious >= 0 && size_t(e.playerPrevious) < e.playerAnimations.size()){
            const Animation& old = e.playerAnimations[size_t(e.playerPrevious)];
            const float step = std::abs(dt * e.speed_scale * e.playerSpeed);
            e.previousTime += step;
            e.previousTime = old.loop ? std::fmod(e.previousTime, std::max(old.length, 0.001f)) : std::min(e.previousTime, old.length);
            e.blendLeft -= std::abs(dt * e.speed_scale);

            if(e.blendLeft > 0){
                from = &old;
                weight = 1 - e.blendLeft / e.blendTotal;
            } else {
                e.playerPrevious = -1;
            }
        }

        applyPlayer(n, a, e.animTime, from, e.previousTime, weight);

        if(finished){
            e.playing = false;
            deferSignal(n.d.id, "animation_finished", {Value(a.name)});
        }
    }

    bool Runtime::preview_animation(uint32_t player, std::string_view name, float time){
        const int index = indexOf(player);

        if(index < 0 || nodes_[size_t(index)].d.type != NodeType::AnimationPlayer) return false;

        //the editor's scene never enters the tree: bind the imported clips and the bones here
        Live& n = nodes_[size_t(index)];

        if(!n.d.more().library.empty()){
            addLibrary(n);

            for(auto& other : nodes_) if(other.d.type == NodeType::BoneAttachment3D && !other.freed) bindBone(other);
        }

        const int animation = findAnimation(n.d.more(), name);

        if(animation < 0) return false;

        applyPlayer(n, n.d.more().playerAnimations[size_t(animation)], time);
        updateTransforms();
        return true;
    }

    // Godot imports a glTF's animations into the AnimationPlayer's library: here they are the clips of the skeleton the
    // player's `library` names, looping like a game's walk cycles.
    void Runtime::addLibrary(Live& player){
        auto& e = player.d.extras();

        for(size_t s = 0; s < description_.skeletons.size(); ++s){
            if(description_.skeletons[s].path != e.library) continue;

            const auto& clips = description_.skeletons[s].clips;

            for(size_t c = 0; c < clips.size() && e.playerAnimations.size() < MaxAnimations; ++c){
                if(findAnimation(e, clips[c].name) >= 0) continue;

                Animation a;
                a.name = clips[c].name;
                a.length = std::max(clips[c].length, 0.001f);
                a.loop = 1;
                a.skeleton = int16_t(s);
                a.clip = int16_t(c);
                e.playerAnimations.push_back(std::move(a));
            }
        }
    }

    void Runtime::bindBone(Live& n){
        const int p = n.parent;
        const int skeleton = p >= 0 && nodes_[size_t(p)].d.type == NodeType::Skeleton3D ? nodes_[size_t(p)].d.more().skeleton : -1;
        int16_t bone = -1;

        if(skeleton >= 0)
            for(size_t b = 0; b < description_.skeletons[size_t(skeleton)].bones.size(); ++b)
                if(description_.skeletons[size_t(skeleton)].bones[b].name == n.d.more().bone_name) bone = int16_t(b);

        if(bone != n.d.more().bone) n.d.extras().bone = bone;
    }

    // Rigid skinning: the clip's poses move the BoneAttachment3D children of every Skeleton3D below the player's parent
    // that uses this skeleton, and the mesh parts inside them follow.
    void Runtime::poseSkeletons(const Live& player, const Animation& a, float time, const Animation* from, float fromTime, float weight){
        const auto& asset = description_.skeletons[size_t(a.skeleton)];
        const size_t count = asset.bones.size();
        std::vector<Vec3> position(count), scale(count);
        std::vector<Quat> rotation(count);
        samplePose(asset, a.clip, time, position, rotation, scale);

        //a crossfade: the previous clip's pose, blended towards this one
        if(from && weight < 1){
            std::vector<Vec3> p0(count), s0(count);
            std::vector<Quat> r0(count);
            samplePose(asset, from->clip, fromTime, p0, r0, s0);

            for(size_t b = 0; b < count; ++b){
                position[b] = p0[b] * (1 - weight) + position[b] * weight;
                scale[b] = s0[b] * (1 - weight) + scale[b] * weight;
                rotation[b] = Quat::slerp(r0[b], rotation[b], weight);
            }
        }

        //each bone relative to the skeleton; the asset's parents form a tree (checked at load)
        std::vector<Transform> global(count);
        std::vector<uint8_t> done(count, 0);

        auto resolve = [&](size_t b, auto& self) -> const Transform&{
            if(!done[b]){
                const Transform local{rotation[b].basis() * Basis::from_scale(scale[b]), position[b]};
                const int p = asset.bones[b].parent;
                global[b] = p >= 0 ? self(size_t(p), self) * local : local;
                done[b] = 1;
            }

            return global[b];
        };

        //the skeletons below the player's parent (Godot's root_node "..")
        std::vector<int> pending{player.parent};

        while(!pending.empty()){
            const int index = pending.back();
            pending.pop_back();

            if(index < 0) continue;

            auto& n = nodes_[size_t(index)];

            for(int child : n.children) if(!nodes_[size_t(child)].freed) pending.push_back(child);

            if(n.d.type != NodeType::Skeleton3D || n.d.more().skeleton != a.skeleton) continue;

            for(int child : n.children){
                auto& c = nodes_[size_t(child)];
                const int bone = c.d.more().bone;

                if(c.freed || c.d.type != NodeType::BoneAttachment3D || bone < 0 || size_t(bone) >= count) continue;

                const Transform& pose = resolve(size_t(bone), resolve);
                Vec3 s;
                const Basis r = pose.basis.orthonormalized(&s);
                const Vec3 e = r.euler();
                c.d.position = pose.origin;
                c.d.rotation = {degrees(e.x), degrees(e.y), degrees(e.z)};
                c.d.scale = s;
            }
        }
    }

}
