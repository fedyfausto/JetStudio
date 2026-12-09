#include "script_host.hpp"
#include "physics.hpp"
#include <algorithm>
#include <cmath>

namespace jetstudio{
    namespace{
        using jetscript::ClassInfo;
        using jetscript::ObjectId;
        using jetscript::Status;
        using jetscript::Type;
        using jetscript::Value;

        enum Property : int{
            Name, Position, Rotation, RotationDegrees, Scale, Visible, GlobalPosition,
            MeshColor, Fov, Near, Far, Current, LightColor, LightEnergy, BackgroundColor, AmbientColor,
            MeshAlpha, UvOffset, UvScale, PerspectiveCorrect, TextureFilter, Text, Size,
            Velocity, LinearVelocity, AngularVelocity, Mass, GravityScale, Freeze, Sleeping, FloorMaxAngle, Monitoring, Disabled,
            CollisionLayer, CollisionMask, Friction, Bounce,
            Emitting, Amount, Lifetime, OneShot, Explosiveness, LifetimeRandomness, Direction, Spread, Gravity,
            InitialVelocityMin, InitialVelocityMax, DampingMin, DampingMax, CurrentScene,
            Frame, Hframes, Vframes, FlipH, FlipV, PixelSize, Modulate, ZIndex, Centered, Offset, AnimationName, SpeedScale, Zoom, Enabled,
            OneWayCollision, WaitTime, Autostart, Paused, TimeLeft, CurrentAnimation, CurrentAnimationPosition, CurrentAnimationLength,
            Autoplay, VisibilityRangeBegin, VisibilityRangeBeginMargin, VisibilityRangeEnd, VisibilityRangeEndMargin,
            VisibilityRangeFadeMode, FogEnabled, FogDepthBegin, FogDepthEnd, LensFlare, CrtScanlines, CrtIntensity, CelShading,
            CelShadingBands, Fxaa, Bloom, Pixelate, ChromaticAberration, MotionBlur, BlendMode, MeshShading, LodBias, WaterMirrorPoint, PlaybackDefaultBlendTime,
            TileSize, CollisionEnabled,
            PropertyCount
        };
        const char* const property_names[PropertyCount] = {
            "name", "position", "rotation", "rotation_degrees", "scale", "visible", "global_position",
            "color", "fov", "near", "far", "current", "light_color", "light_energy", "background_color", "ambient_color",
            "alpha", "uv_offset", "uv_scale", "perspective_correct", "texture_filter", "text", "size",
            "velocity", "linear_velocity", "angular_velocity", "mass", "gravity_scale", "freeze", "sleeping", "floor_max_angle", "monitoring",
            "disabled", "collision_layer", "collision_mask", "friction", "bounce",
            "emitting", "amount", "lifetime", "one_shot", "explosiveness", "lifetime_randomness", "direction", "spread", "gravity",
            "initial_velocity_min", "initial_velocity_max", "damping_min", "damping_max", "current_scene",
            "frame", "hframes", "vframes", "flip_h", "flip_v", "pixel_size", "modulate", "z_index", "centered", "offset", "animation",
            "speed_scale", "zoom", "enabled", "one_way_collision", "wait_time", "autostart", "paused", "time_left", "current_animation",
            "current_animation_position", "current_animation_length", "autoplay", "visibility_range_begin",
            "visibility_range_begin_margin", "visibility_range_end", "visibility_range_end_margin", "visibility_range_fade_mode",
            "fog_enabled", "fog_depth_begin", "fog_depth_end", "lens_flare", "crt_scanlines", "crt_intensity", "cel_shading",
            "cel_shading_bands", "fxaa", "bloom", "pixelate", "chromatic_aberration", "motion_blur", "blend_mode", "shading", "lod_bias", "water_mirror_point",
            "playback_default_blend_time", "tile_size", "collision_enabled"};

        enum Method : int{
            GetNode, GetNodeOrNull, GetParent, GetChildren, GetChild, GetChildCount, FindChild, QueueFree,
            Translate, RotateX, RotateY, RotateZ, LookAt, Show, Hide, IsVisibleInTree, MakeCurrent,
            IsActionPressed, IsActionJustPressed, IsActionJustReleased, GetAxis,
            MoveAndSlide, IsOnFloor, IsOnWall, IsOnCeiling, GetFloorNormal, ApplyCentralImpulse, ApplyImpulse, ApplyCentralForce,
            GetOverlappingBodies, HasOverlappingBodies, OverlapsBody, Restart, GetTree, ChangeSceneToFile, ReloadCurrentScene,
            AddChild, RemoveChild, Instantiate, Rotate, Play, Stop, IsPlaying, GetOverlappingAreas, HasOverlappingAreas, OverlapsArea,
            Start, IsStopped,
            CreateTween, TweenProperty, TweenInterval, TweenCallback, TweenMethod, SetLoops, SetParallel, Parallel, Chain, SetTrans,
            SetEase, SetSpeedScale, Kill, Pause, IsRunning, IsValid, BindNode, GetTotalElapsedTime, From, FromCurrent, AsRelative,
            SetDelay, PlayBackwards, Seek, HasAnimation, GetAnimationList, UnprojectPosition, IsPositionBehind,
            SetCell, EraseCell, ClearCells, GetCellSourceId, GetCellAtlasCoords, GetCellAlternativeTile, GetUsedCells, GetUsedCellsById,
            LocalToMap, MapToLocal, GetSurroundingCells,
            MethodCount
        };
        const char* const methodNames[MethodCount] = {
            "get_node", "get_node_or_null", "get_parent", "get_children", "get_child", "get_child_count", "find_child", "queue_free",
            "translate", "rotate_x", "rotate_y", "rotate_z", "look_at", "show", "hide", "is_visible_in_tree", "make_current",
            "is_action_pressed", "is_action_just_pressed", "is_action_just_released", "get_axis",
            "move_and_slide", "is_on_floor", "is_on_wall", "is_on_ceiling", "get_floor_normal", "apply_central_impulse", "apply_impulse",
            "apply_central_force", "get_overlapping_bodies", "has_overlapping_bodies", "overlaps_body", "restart", "get_tree",
            "change_scene_to_file", "reload_current_scene", "add_child", "remove_child", "instantiate", "rotate", "play", "stop", "is_playing",
            "get_overlapping_areas", "has_overlapping_areas", "overlaps_area", "start", "is_stopped",
            "create_tween", "tween_property", "tween_interval", "tween_callback", "tween_method", "set_loops", "set_parallel", "parallel",
            "chain", "set_trans", "set_ease", "set_speed_scale", "kill", "pause", "is_running", "is_valid", "bind_node",
            "get_total_elapsed_time", "from", "from_current", "as_relative", "set_delay", "play_backwards", "seek", "has_animation",
            "get_animation_list", "unproject_position", "is_position_behind",
            "set_cell", "erase_cell", "clear", "get_cell_source_id", "get_cell_atlas_coords", "get_cell_alternative_tile", "get_used_cells",
            "get_used_cells_by_id", "local_to_map", "map_to_local", "get_surrounding_cells"};

        const std::vector<ClassInfo>& classList(){
            static const std::vector<ClassInfo> classes = [] {
                std::vector<ClassInfo> c;
                auto add = [&](const char* name, const char* base, std::vector<jetscript::PropertyInfo> properties,
                               std::vector<jetscript::MethodInfo> methods, std::vector<jetscript::SignalInfo> signals = {}){
                    c.push_back({name, base, std::move(properties), std::move(methods), std::move(signals), {}});
                };

                const std::vector<jetscript::SignalInfo> areaSignals = {
                    {"body_entered", {"body"}}, {"body_exited", {"body"}}, {"area_entered", {"area"}}, {"area_exited", {"area"}}};
                add("Node", "", {{"name", Type::String, true}},
                    {{"get_node", 1, 1, Type::Object}, {"get_node_or_null", 1, 1, Type::Object}, {"get_parent", 0, 0, Type::Object},
                     {"get_children", 0, 0, Type::Array}, {"get_child", 1, 1, Type::Object}, {"get_child_count", 0, 0, Type::Int},
                     {"find_child", 1, 1, Type::Object}, {"queue_free", 0, 0, Type::Nil}, {"get_tree", 0, 0, Type::Object},
                     {"add_child", 1, 2, Type::Nil}, {"remove_child", 1, 1, Type::Nil}, {"create_tween", 0, 0, Type::Object},
                     //run by the VM, listed for the editor's completion
                     {"connect", 2, 3, Type::Int}, {"disconnect", 2, 2, Type::Nil}, {"is_connected", 2, 2, Type::Bool},
                     {"emit_signal", 1, -1, Type::Int}, {"has_signal", 1, 1, Type::Bool}});
                add("Node3D", "Node",
                    {{"position", Type::Vector3}, {"rotation", Type::Vector3}, {"rotation_degrees", Type::Vector3}, {"scale", Type::Vector3},
                     {"visible", Type::Bool}, {"global_position", Type::Vector3}},
                    {{"translate", 1, 1}, {"rotate_x", 1, 1}, {"rotate_y", 1, 1}, {"rotate_z", 1, 1}, {"look_at", 1, 2},
                     {"show", 0, 0}, {"hide", 0, 0}, {"is_visible_in_tree", 0, 0, Type::Bool}});
                //Godot's base of MeshInstance3D and Sprite3D
                add("GeometryInstance3D", "Node3D",
                    {{"visibility_range_begin", Type::Float}, {"visibility_range_begin_margin", Type::Float}, {"visibility_range_end", Type::Float},
                     {"visibility_range_end_margin", Type::Float}, {"visibility_range_fade_mode", Type::Int}, {"lod_bias", Type::Float}}, {});
                c.back().constants = {{"VISIBILITY_RANGE_FADE_DISABLED", 0}, {"VISIBILITY_RANGE_FADE_SELF", 1},
                                      {"VISIBILITY_RANGE_FADE_DEPENDENCIES", 2}};
                add("MeshInstance3D", "GeometryInstance3D", {{"color", Type::Color}, {"alpha", Type::Float}, {"uv_offset", Type::Vector3},
                    {"uv_scale", Type::Vector3}, {"perspective_correct", Type::Bool}, {"texture_filter", Type::Int}, {"shading", Type::Int},
                    {"water_mirror_point", Type::Vector3}}, {});
                //the Inspector's Shading, in its order
                c.back().constants = {{"SHADING_GOURAUD", 0}, {"SHADING_FLAT", 1}, {"SHADING_UNLIT", 2}, {"SHADING_PHONG", 3},
                                      {"SHADING_ADDITIVE", 4}, {"SHADING_WATER", 5}, {"SHADING_SUBTRACT", 6}, {"SHADING_MULTIPLY", 7}};
                add("Camera3D", "Node3D", {{"fov", Type::Float}, {"near", Type::Float}, {"far", Type::Float}, {"current", Type::Bool}},
                    {{"make_current", 0, 0}, {"unproject_position", 1, 1, Type::Vector2}, {"is_position_behind", 1, 1, Type::Bool}});
                add("DirectionalLight3D", "Node3D", {{"light_color", Type::Color}, {"light_energy", Type::Float}, {"lens_flare", Type::Bool}}, {});
                add("WorldEnvironment", "Node", {{"background_color", Type::Color}, {"ambient_color", Type::Color}, {"fog_enabled", Type::Bool},
                    {"fog_depth_begin", Type::Float}, {"fog_depth_end", Type::Float}, {"crt_scanlines", Type::Bool}, {"crt_intensity", Type::Float},
                    {"cel_shading", Type::Bool}, {"cel_shading_bands", Type::Int}, {"fxaa", Type::Bool}, {"bloom", Type::Bool},
                    {"pixelate", Type::Bool}, {"chromatic_aberration", Type::Bool}, {"motion_blur", Type::Bool}}, {});
                //controls: position and size are screen pixels (x, y)
                add("Control", "Node", {{"position", Type::Vector2}, {"size", Type::Vector2}, {"visible", Type::Bool}, {"alpha", Type::Float},
                    {"blend_mode", Type::Int}}, {{"show", 0, 0}, {"hide", 0, 0}});
                add("Label", "Control", {{"text", Type::String}, {"color", Type::Color}}, {});
                add("TextureRect", "Control", {{"color", Type::Color}}, {});
                add("ColorRect", "Control", {{"color", Type::Color}}, {});
                //physics, with Godot's class hierarchy
                add("CollisionObject3D", "Node3D", {{"collision_layer", Type::Int}, {"collision_mask", Type::Int}}, {});
                add("PhysicsBody3D", "CollisionObject3D", {}, {});
                add("StaticBody3D", "PhysicsBody3D", {{"friction", Type::Float}, {"bounce", Type::Float}}, {});
                add("CharacterBody3D", "PhysicsBody3D", {{"velocity", Type::Vector3}, {"floor_max_angle", Type::Float}},
                    {{"move_and_slide", 0, 0, Type::Bool}, {"is_on_floor", 0, 0, Type::Bool}, {"is_on_wall", 0, 0, Type::Bool},
                     {"is_on_ceiling", 0, 0, Type::Bool}, {"get_floor_normal", 0, 0, Type::Vector3}});
                add("RigidBody3D", "PhysicsBody3D",
                    {{"linear_velocity", Type::Vector3}, {"angular_velocity", Type::Vector3}, {"mass", Type::Float}, {"gravity_scale", Type::Float},
                     {"freeze", Type::Bool}, {"sleeping", Type::Bool}, {"friction", Type::Float}, {"bounce", Type::Float}},
                    {{"apply_central_impulse", 1, 1}, {"apply_impulse", 1, 2}, {"apply_central_force", 1, 1}});
                add("Area3D", "CollisionObject3D", {{"monitoring", Type::Bool}},
                    {{"get_overlapping_bodies", 0, 0, Type::Array}, {"has_overlapping_bodies", 0, 0, Type::Bool}, {"overlaps_body", 1, 1, Type::Bool},
                     {"get_overlapping_areas", 0, 0, Type::Array}, {"has_overlapping_areas", 0, 0, Type::Bool}, {"overlaps_area", 1, 1, Type::Bool}},
                    areaSignals);
                add("CollisionShape3D", "Node3D", {{"disabled", Type::Bool}}, {});
                add("CPUParticles3D", "Node3D",
                    {{"emitting", Type::Bool}, {"amount", Type::Int}, {"lifetime", Type::Float}, {"one_shot", Type::Bool},
                     {"explosiveness", Type::Float}, {"lifetime_randomness", Type::Float}, {"direction", Type::Vector3}, {"spread", Type::Float},
                     {"gravity", Type::Vector3}, {"initial_velocity_min", Type::Float}, {"initial_velocity_max", Type::Float},
                     {"damping_min", Type::Float}, {"damping_max", Type::Float}, {"color", Type::Color}, {"alpha", Type::Float}},
                    {{"restart", 0, 0}}, {{"finished", {}}});
                add("Sprite3D", "GeometryInstance3D",
                    {{"frame", Type::Int}, {"hframes", Type::Int}, {"vframes", Type::Int}, {"flip_h", Type::Bool}, {"flip_v", Type::Bool},
                     {"pixel_size", Type::Float}, {"modulate", Type::Color}}, {});
                add("PackedScene", "", {}, {{"instantiate", 0, 0, Type::Object}});
                //Godot sets blend_mode on the node's CanvasItemMaterial; here it is the node's own property
                add("CanvasItemMaterial", "", {}, {});
                c.back().constants = {{"BLEND_MODE_MIX", 0}, {"BLEND_MODE_ADD", 1}, {"BLEND_MODE_SUB", 2}, {"BLEND_MODE_MUL", 3}};
                //2D, Godot's classes: positions in canvas pixels (y down), rotation in radians, clockwise.
                add("Node2D", "Node",
                    {{"position", Type::Vector2}, {"rotation", Type::Float}, {"rotation_degrees", Type::Float}, {"scale", Type::Vector2},
                     {"global_position", Type::Vector2}, {"visible", Type::Bool}, {"z_index", Type::Int}, {"modulate", Type::Color},
                     {"alpha", Type::Float}, {"blend_mode", Type::Int}},
                    {{"translate", 1, 1}, {"rotate", 1, 1}, {"look_at", 1, 1}, {"show", 0, 0}, {"hide", 0, 0},
                     {"is_visible_in_tree", 0, 0, Type::Bool}});
                add("Sprite2D", "Node2D",
                    {{"frame", Type::Int}, {"hframes", Type::Int}, {"vframes", Type::Int}, {"flip_h", Type::Bool}, {"flip_v", Type::Bool},
                     {"centered", Type::Bool}, {"offset", Type::Vector2}}, {});
                add("AnimatedSprite2D", "Node2D",
                    {{"frame", Type::Int}, {"flip_h", Type::Bool}, {"flip_v", Type::Bool}, {"centered", Type::Bool}, {"offset", Type::Vector2},
                     {"animation", Type::String}, {"speed_scale", Type::Float}},
                    {{"play", 0, 1}, {"stop", 0, 0}, {"is_playing", 0, 0, Type::Bool}}, {{"animation_finished", {}}});
                add("Camera2D", "Node2D", {{"offset", Type::Vector2}, {"zoom", Type::Vector2}, {"enabled", Type::Bool}},
                    {{"make_current", 0, 0}});
                //Godot's TileMapLayer, its TileSet folded in: one atlas (source 0) of tile_size tiles. Cells are Vector2i (Vector2 here).
                add("TileMapLayer", "Node2D",
                    {{"tile_size", Type::Vector2}, {"collision_enabled", Type::Bool}, {"collision_layer", Type::Int}, {"collision_mask", Type::Int}},
                    {{"set_cell", 1, 4}, {"erase_cell", 1, 1}, {"clear", 0, 0}, {"get_cell_source_id", 1, 1, Type::Int},
                     {"get_cell_atlas_coords", 1, 1, Type::Vector2}, {"get_cell_alternative_tile", 1, 1, Type::Int},
                     {"get_used_cells", 0, 0, Type::Array}, {"get_used_cells_by_id", 0, 3, Type::Array},
                     {"local_to_map", 1, 1, Type::Vector2}, {"map_to_local", 1, 1, Type::Vector2},
                     {"get_surrounding_cells", 1, 1, Type::Array}});
                //the alternative_tile flags of set_cell()
                add("TileSetAtlasSource", "", {}, {});
                c.back().constants = {{"TRANSFORM_FLIP_H", TileFlipH}, {"TRANSFORM_FLIP_V", TileFlipV}, {"TRANSFORM_TRANSPOSE", TileTranspose}};

                //2D physics: the same bodies in pixels, y down.
                add("CollisionObject2D", "Node2D", {{"collision_layer", Type::Int}, {"collision_mask", Type::Int}}, {});
                add("PhysicsBody2D", "CollisionObject2D", {}, {});
                add("StaticBody2D", "PhysicsBody2D", {{"friction", Type::Float}, {"bounce", Type::Float}}, {});
                add("CharacterBody2D", "PhysicsBody2D", {{"velocity", Type::Vector2}, {"floor_max_angle", Type::Float}},
                    {{"move_and_slide", 0, 0, Type::Bool}, {"is_on_floor", 0, 0, Type::Bool}, {"is_on_wall", 0, 0, Type::Bool},
                     {"is_on_ceiling", 0, 0, Type::Bool}, {"get_floor_normal", 0, 0, Type::Vector2}});
                add("RigidBody2D", "PhysicsBody2D",
                    {{"linear_velocity", Type::Vector2}, {"angular_velocity", Type::Float}, {"mass", Type::Float}, {"gravity_scale", Type::Float},
                     {"freeze", Type::Bool}, {"sleeping", Type::Bool}, {"friction", Type::Float}, {"bounce", Type::Float}},
                    {{"apply_central_impulse", 1, 1}, {"apply_impulse", 1, 2}, {"apply_central_force", 1, 1}});
                add("Area2D", "CollisionObject2D", {{"monitoring", Type::Bool}},
                    {{"get_overlapping_bodies", 0, 0, Type::Array}, {"has_overlapping_bodies", 0, 0, Type::Bool}, {"overlaps_body", 1, 1, Type::Bool},
                     {"get_overlapping_areas", 0, 0, Type::Array}, {"has_overlapping_areas", 0, 0, Type::Bool}, {"overlaps_area", 1, 1, Type::Bool}},
                    areaSignals);
                add("CollisionShape2D", "Node2D", {{"disabled", Type::Bool}, {"one_way_collision", Type::Bool}}, {});
                add("Timer", "Node",
                    {{"wait_time", Type::Float}, {"one_shot", Type::Bool}, {"autostart", Type::Bool}, {"paused", Type::Bool},
                     {"time_left", Type::Float, true}},
                    {{"start", 0, 1}, {"stop", 0, 0}, {"is_stopped", 0, 0, Type::Bool}}, {{"timeout", {}}});
                add("AnimationPlayer", "Node",
                    {{"current_animation", Type::String}, {"current_animation_position", Type::Float, true},
                     {"current_animation_length", Type::Float, true}, {"autoplay", Type::String}, {"speed_scale", Type::Float},
                     {"playback_default_blend_time", Type::Float}},
                    {{"play", 0, 4}, {"play_backwards", 0, 2}, {"stop", 0, 1}, {"pause", 0, 0}, {"is_playing", 0, 0, Type::Bool},
                     {"seek", 1, 2}, {"has_animation", 1, 1, Type::Bool}, {"get_animation_list", 0, 0, Type::Array}},
                    {{"animation_started", {"anim_name"}}, {"animation_finished", {"anim_name"}}});
                add("SceneTree", "", {{"current_scene", Type::Object, true}},
                    {{"change_scene_to_file", 1, 1, Type::Int}, {"reload_current_scene", 0, 0, Type::Int}, {"create_tween", 0, 0, Type::Object}});
                add("Tween", "", {},
                    {{"tween_property", 4, 4, Type::Object}, {"tween_interval", 1, 1, Type::Object}, {"tween_callback", 1, 1, Type::Object},
                     {"tween_method", 4, 4, Type::Object}, {"set_loops", 0, 1, Type::Object}, {"set_parallel", 0, 1, Type::Object},
                     {"parallel", 0, 0, Type::Object}, {"chain", 0, 0, Type::Object}, {"set_trans", 1, 1, Type::Object},
                     {"set_ease", 1, 1, Type::Object}, {"set_speed_scale", 1, 1, Type::Object}, {"bind_node", 1, 1, Type::Object},
                     {"kill", 0, 0}, {"stop", 0, 0}, {"pause", 0, 0}, {"play", 0, 0}, {"is_running", 0, 0, Type::Bool},
                     {"is_valid", 0, 0, Type::Bool}, {"get_total_elapsed_time", 0, 0, Type::Float}},
                    {{"finished", {}}, {"step_finished", {"idx"}}, {"loop_finished", {"loop_count"}}});
                c.back().constants = {{"TRANS_LINEAR", 0}, {"TRANS_SINE", 1}, {"TRANS_QUINT", 2}, {"TRANS_QUART", 3}, {"TRANS_QUAD", 4},
                                      {"TRANS_EXPO", 5}, {"TRANS_ELASTIC", 6}, {"TRANS_CUBIC", 7}, {"TRANS_CIRC", 8}, {"TRANS_BOUNCE", 9},
                                      {"TRANS_BACK", 10}, {"TRANS_SPRING", 11}, {"EASE_IN", 0}, {"EASE_OUT", 1}, {"EASE_IN_OUT", 2},
                                      {"EASE_OUT_IN", 3}};
                add("Tweener", "", {}, {}, {{"finished", {}}});
                add("PropertyTweener", "Tweener", {},
                    {{"from", 1, 1, Type::Object}, {"from_current", 0, 0, Type::Object}, {"as_relative", 0, 0, Type::Object},
                     {"set_trans", 1, 1, Type::Object}, {"set_ease", 1, 1, Type::Object}, {"set_delay", 1, 1, Type::Object}});
                add("IntervalTweener", "Tweener", {}, {});
                add("CallbackTweener", "Tweener", {}, {{"set_delay", 1, 1, Type::Object}});
                add("MethodTweener", "Tweener", {},
                    {{"set_trans", 1, 1, Type::Object}, {"set_ease", 1, 1, Type::Object}, {"set_delay", 1, 1, Type::Object}});
                add("Input", "", {},
                    {{"is_action_pressed", 1, 1, Type::Bool}, {"is_action_just_pressed", 1, 1, Type::Bool},
                     {"is_action_just_released", 1, 1, Type::Bool}, {"get_axis", 2, 2, Type::Float}});
                return c;
            }();
            return classes;
        }

        jetscript::Color toColor(uint32_t c){ return {((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f}; }
        uint32_t fromColor(jetscript::Color c){
            auto channel = [](float v){ return uint32_t(std::lround(std::clamp(std::isfinite(v) ? v : 0.0f, 0.0f, 1.0f) * 255)); };
            return channel(c.r) << 16 | channel(c.g) << 8 | channel(c.b);
        }
        Vec3 toVec(jetscript::Vector3 v){ return {v.x, v.y, v.z}; }
        jetscript::Vector3 fromVec(Vec3 v){ return {v.x, v.y, v.z}; }

        bool hasProperty(NodeType type, int p){
            switch(p){
                case Name: return true;
                case Position: case Visible: return isNode3d(type) || is_control(type) || isNode2d(type);
                case Rotation: case RotationDegrees: case Scale: case GlobalPosition: return isNode3d(type) || isNode2d(type);
                case MeshColor: return type == NodeType::MeshInstance3D || type == NodeType::CPUParticles3D || is_control(type);
                case MeshAlpha: return type == NodeType::MeshInstance3D || type == NodeType::CPUParticles3D || is_control(type) || isNode2d(type);
                case ZIndex: return isNode2d(type);
                case Centered: return type == NodeType::Sprite2D || type == NodeType::AnimatedSprite2D;
                case Offset: return type == NodeType::Sprite2D || type == NodeType::AnimatedSprite2D || type == NodeType::Camera2D;
                case AnimationName: return type == NodeType::AnimatedSprite2D;
                case SpeedScale: return type == NodeType::AnimatedSprite2D || type == NodeType::AnimationPlayer;
                case CurrentAnimation: case CurrentAnimationPosition: case CurrentAnimationLength: case Autoplay:
                case PlaybackDefaultBlendTime:
                    return type == NodeType::AnimationPlayer;
                case Zoom: case Enabled: return type == NodeType::Camera2D;
                case TileSize: case CollisionEnabled: return type == NodeType::TileMapLayer;
                case UvOffset: case UvScale: case PerspectiveCorrect: case TextureFilter: case MeshShading: case WaterMirrorPoint:
                    return type == NodeType::MeshInstance3D;
                case BlendMode: return isNode2d(type) || is_control(type);
                case Text: return type == NodeType::Label;
                case Size: return is_control(type);
                case Fov: case Near: case Far: case Current: return type == NodeType::Camera3D;
                case LightColor: case LightEnergy: case LensFlare: return type == NodeType::DirectionalLight3D;
                case BackgroundColor: case AmbientColor: case FogEnabled: case FogDepthBegin: case FogDepthEnd: case CrtScanlines:
                case CrtIntensity: case CelShading: case CelShadingBands: case Fxaa: case Bloom: case Pixelate: case ChromaticAberration:
                case MotionBlur:
                    return type == NodeType::WorldEnvironment;
                case VisibilityRangeBegin: case VisibilityRangeBeginMargin: case VisibilityRangeEnd: case VisibilityRangeEndMargin:
                case VisibilityRangeFadeMode: case LodBias:
                    return type == NodeType::MeshInstance3D || type == NodeType::Sprite3D;
                case Velocity: case FloorMaxAngle: return physics::isCharacter(type);
                case LinearVelocity: case AngularVelocity: case Mass: case GravityScale: case Freeze: case Sleeping: return physics::isRigid(type);
                case Friction: case Bounce:
                    return physics::isRigid(type) || type == NodeType::StaticBody3D || type == NodeType::StaticBody2D;
                case Monitoring: return physics::isArea(type);
                case Disabled: return physics::isCollisionShape(type);
                case OneWayCollision: return type == NodeType::CollisionShape2D;
                case CollisionLayer: case CollisionMask: return physics::isCollisionObject(type) || type == NodeType::TileMapLayer;
                case OneShot: return type == NodeType::CPUParticles3D || type == NodeType::Timer;
                case WaitTime: case Autostart: case Paused: case TimeLeft: return type == NodeType::Timer;
                case Emitting: case Amount: case Lifetime: case Explosiveness: case LifetimeRandomness: case Direction:
                case Spread: case Gravity: case InitialVelocityMin: case InitialVelocityMax: case DampingMin: case DampingMax:
                    return type == NodeType::CPUParticles3D;
                case Frame: case FlipH: case FlipV: return type == NodeType::Sprite3D || type == NodeType::Sprite2D || type == NodeType::AnimatedSprite2D;
                case Hframes: case Vframes: return type == NodeType::Sprite3D || type == NodeType::Sprite2D;
                case PixelSize: return type == NodeType::Sprite3D;
                case Modulate: return type == NodeType::Sprite3D || isNode2d(type);
            }

            return false;
        }
        bool nodeHasMethod(NodeType type, int m){
            if(m <= QueueFree || m == GetTree || m == AddChild || m == RemoveChild) return true;

            if(m == Show || m == Hide) return isNode3d(type) || is_control(type) || isNode2d(type);

            if(m == Translate || m == LookAt || m == IsVisibleInTree || m == Rotate) return isNode3d(type) ? m != Rotate : isNode2d(type);

            if(m <= IsVisibleInTree) return isNode3d(type);

            if(m == MakeCurrent) return type == NodeType::Camera3D || type == NodeType::Camera2D;

            if(m == UnprojectPosition || m == IsPositionBehind) return type == NodeType::Camera3D;

            if(m == Play || m == IsPlaying) return type == NodeType::AnimatedSprite2D || type == NodeType::AnimationPlayer;

            if(m == Stop) return type == NodeType::AnimatedSprite2D || type == NodeType::Timer || type == NodeType::AnimationPlayer;

            if(m == Pause || m == PlayBackwards || m == Seek || m == HasAnimation || m == GetAnimationList) return type == NodeType::AnimationPlayer;

            if(m == Start || m == IsStopped) return type == NodeType::Timer;

            if(m == CreateTween) return true;

            if(m >= MoveAndSlide && m <= GetFloorNormal) return physics::isCharacter(type);

            if(m >= ApplyCentralImpulse && m <= ApplyCentralForce) return physics::isRigid(type);

            if((m >= GetOverlappingBodies && m <= OverlapsBody) || (m >= GetOverlappingAreas && m <= OverlapsArea)) return physics::isArea(type);

            if(m == Restart) return type == NodeType::CPUParticles3D;

            if(m >= SetCell && m <= GetSurroundingCells) return type == NodeType::TileMapLayer;

            return false;
        }
    }

    ScriptHost::ScriptHost(Runtime* runtime) : runtime_(runtime){}

    const std::vector<jetscript::ClassInfo>& ScriptHost::classes() const{ return classList(); }

    const jetscript::ClassInfo* ScriptHost::findClass(std::string_view name) const{
        for(const auto& c : classList()) if(c.name == name) return &c;

        return nullptr;
    }

    // load()/preload(): a scene of the package as a PackedScene, by path.
    ObjectId ScriptHost::resource(std::string_view path) const{
        if(!runtime_) return 0;

        if(path == runtime_->description_.path) return SceneIdBase;

        const auto& scenes = runtime_->description_.scenes;

        for(size_t i = 0; i < scenes.size(); ++i)
            if(scenes[i].path == path) return SceneIdBase + 1 + ObjectId(i);

        return 0;
    }

    std::string_view ScriptHost::scenePath(ObjectId id) const{
        if(!runtime_ || id < SceneIdBase || id >= AutoloadIdBase) return {};

        const size_t i = id - SceneIdBase;
        const auto& d = runtime_->description_;

        if(i == 0) return d.path;

        return i <= d.scenes.size() ? std::string_view(d.scenes[i - 1].path) : std::string_view();
    }

    // Tweens stay objects after they finish, as Godot's RefCounted ones: ids are never reused.
    bool ScriptHost::isTween(ObjectId id) const{
        return runtime_ && ((id >= TweenIdBase && id < runtime_->nextTweenId_) || (id >= TweenerIdBase && id < runtime_->nextTweenerId_));
    }

    std::string_view ScriptHost::classOf(ObjectId id) const{
        if(id == InputId) return "Input";

        if(id == TreeId) return "SceneTree";

        if(isTween(id)){
            if(id < TweenerIdBase) return "Tween";

            const auto* tw = runtime_->tweenerOf(id);

            if(!tw) return "Tweener";

            switch(tw->kind){
                case Runtime::Tweener::Kind::Property: return "PropertyTweener";
                case Runtime::Tweener::Kind::Interval: return "IntervalTweener";
                case Runtime::Tweener::Kind::Callback: return "CallbackTweener";
                case Runtime::Tweener::Kind::Method: return "MethodTweener";
            }
        }

        if(!scenePath(id).empty()) return "PackedScene";

        if(!runtime_) return {};

        const int index = runtime_->indexOf(id);

        if(index < 0 || runtime_->nodes_[index].freed) return {};

        return nodeTypeName(runtime_->nodes_[index].d.type);
    }

    int ScriptHost::propertyId(std::string_view name) const{
        for(int i = 0; i < PropertyCount; ++i) if(name == property_names[i]) return i;

        return -1;
    }
    int ScriptHost::methodId(std::string_view name) const{
        for(int i = 0; i < MethodCount; ++i) if(name == methodNames[i]) return i;

        return -1;
    }
    ObjectId ScriptHost::singleton(std::string_view name) const{
        if(name == "Input") return InputId;

        if(runtime_){
            const auto& autoloads = runtime_->description_.autoloads;

            for(size_t i = 0; i < autoloads.size(); ++i)
                if(autoloads[i].name == name) return AutoloadIdBase + uint32_t(i);
        }

        for(size_t i = 0; i < autoloadNames_.size(); ++i)
            if(autoloadNames_[i] == name) return AutoloadIdBase + uint32_t(i);

        return 0;
    }

    // From the node types, so the device never builds the class list (it is for the compiler).
    bool ScriptHost::has_signal(ObjectId id, std::string_view name) const{
        if(!runtime_) return false;

        if(isTween(id)) return name == "finished" || (id < TweenerIdBase && (name == "step_finished" || name == "loop_finished"));

        const int index = runtime_->indexOf(id);

        if(index < 0 || runtime_->nodes_[index].freed) return false;

        const NodeType type = runtime_->nodes_[index].d.type;

        if(physics::isArea(type))
            return name == "body_entered" || name == "body_exited" || name == "area_entered" || name == "area_exited";

        if(type == NodeType::Timer) return name == "timeout";

        if(type == NodeType::AnimatedSprite2D) return name == "animation_finished";

        if(type == NodeType::CPUParticles3D) return name == "finished";

        if(type == NodeType::AnimationPlayer) return name == "animation_started" || name == "animation_finished";

        return false;
    }

    bool ScriptHost::has_method(ObjectId id, std::string_view name) const{
        const int m = methodId(name);

        if(m < 0) return false;

        if(id == InputId) return m >= IsActionPressed && m <= GetAxis;

        if(id == TreeId) return m == ChangeSceneToFile || m == ReloadCurrentScene || m == CreateTween;

        if(isTween(id)){
            const ClassInfo* info = findClass(classOf(id));

            if(info)
                for(const auto& method : info->methods)
                    if(method.name == name) return true;

            return false;
        }

        if(!scenePath(id).empty()) return m == Instantiate;

        if(!runtime_) return false;

        const int index = runtime_->indexOf(id);
        return index >= 0 && !runtime_->nodes_[index].freed && nodeHasMethod(runtime_->nodes_[index].d.type, m);
    }

    std::string ScriptHost::describe(ObjectId id) const{
        if(id == InputId) return "<Input>";

        if(id == TreeId) return "<SceneTree>";

        if(isTween(id)) return "<" + std::string(classOf(id)) + "#" + std::to_string(id) + ">";

        if(!scenePath(id).empty()) return "<PackedScene:" + std::string(scenePath(id)) + ">";

        if(runtime_){
            const int index = runtime_->indexOf(id);

            if(index >= 0 && !runtime_->nodes_[index].freed){
                const auto& d = runtime_->nodes_[index].d;
                return d.name + ":<" + nodeTypeName(d.type) + "#" + std::to_string(d.id) + ">";
            }
        }

        return "<Freed Object>";
    }

    void ScriptHost::print(std::string_view text, bool isError){
        if(runtime_) runtime_->log(std::string(text), isError);
    }

    // Built from the authored values, which scripts may have just changed.
    static Transform globalOf(const Runtime::Nodes& nodes, int index){
        Transform result;
        std::vector<int> chain;

        for(int i = index; i >= 0 && isNode3d(nodes[i].d.type); i = nodes[i].parent) chain.push_back(i);

        for(auto it = chain.rbegin(); it != chain.rend(); ++it){
            const auto& d = nodes[*it].d;
            result = result * localTransform(d.position, d.rotation, d.scale);
        }

        return result;
    }
    static Transform parentGlobalOf(const Runtime::Nodes& nodes, int index){
        const int parent = nodes[index].parent;
        return parent >= 0 && isNode3d(nodes[parent].d.type) ? globalOf(nodes, parent) : Transform{};
    }

    // 2D: the canvas transform through the 2D parents, from the authored values.
    static Transform local2D(const NodeDesc& d){
        return localTransform({d.position.x, d.position.y, 0}, {0, 0, d.rotation.z}, {d.scale.x, d.scale.y, 1});
    }
    static Transform global2D(const Runtime::Nodes& nodes, int index){
        Transform result;
        std::vector<int> chain;

        for(int i = index; i >= 0 && isNode2d(nodes[i].d.type); i = nodes[i].parent) chain.push_back(i);

        for(auto it = chain.rbegin(); it != chain.rend(); ++it) result = result * local2D(nodes[*it].d);

        return result;
    }
    static Transform parentGlobal2D(const Runtime::Nodes& nodes, int index){
        const int parent = nodes[index].parent;
        return parent >= 0 && isNode2d(nodes[parent].d.type) ? global2D(nodes, parent) : Transform{};
    }
    static jetscript::Vector2 to2(Vec3 v){ return {v.x, v.y}; }

    Status ScriptHost::getProperty(ObjectId id, int p, Value& out, std::string& error){
        if(!runtime_ || id == InputId || !scenePath(id).empty()) return Status::NotFound;

        if(id == TreeId){
            if(p != CurrentScene) return Status::NotFound;

            out = runtime_->nodes_.empty() ? Value() : Value::object(runtime_->nodes_[0].d.id);
            return Status::Ok;
        }

        const int index = runtime_->indexOf(id);

        if(index < 0 || runtime_->nodes_[index].freed){ error = "Attempt to access a previously freed instance."; return Status::Error; }
        const auto& live = runtime_->nodes_[index];
        const auto& d = live.d;

        if(p < 0 || p >= PropertyCount || !hasProperty(d.type, p)) return Status::NotFound;

        if(isNode2d(d.type)){
            switch(p){
                case Position: out = Value(to2(d.position)); return Status::Ok;
                case Rotation: out = Value(radians(d.rotation.z)); return Status::Ok;
                case RotationDegrees: out = Value(d.rotation.z); return Status::Ok;
                case Scale: out = Value(to2(d.scale)); return Status::Ok;
                case GlobalPosition: out = Value(to2(global2D(runtime_->nodes_, index).origin)); return Status::Ok;
                case ZIndex: out = Value(jetscript::Int(d.z_index)); return Status::Ok;
                case Centered: out = Value(d.centered); return Status::Ok;
                case Offset: out = Value(jetscript::Vector2{d.offset[0], d.offset[1]}); return Status::Ok;
                case AnimationName: out = Value(d.more().animation); return Status::Ok;
                case SpeedScale: out = Value(d.more().speed_scale); return Status::Ok;
                case Zoom: out = Value(jetscript::Vector2{d.more().zoom[0], d.more().zoom[1]}); return Status::Ok;
                case Enabled: out = Value(d.more().current); return Status::Ok;
                case Velocity: case LinearVelocity: out = Value(to2(live.motion().velocity)); return Status::Ok;
                case AngularVelocity: out = Value(live.motion().angular.z); return Status::Ok;
                case OneWayCollision: out = Value(d.more().oneWay); return Status::Ok;
                case TileSize: out = Value(jetscript::Vector2{float(d.more().tile_size[0]), float(d.more().tile_size[1])}); return Status::Ok;
                case CollisionEnabled: out = Value(d.more().collision_enabled); return Status::Ok;
                default: break;
            }
        }

        switch(p){
            case Name: out = Value(d.name); break;
            case Velocity: case LinearVelocity: out = Value(fromVec(live.motion().velocity)); break;
            case AngularVelocity: out = Value(fromVec(live.motion().angular)); break;
            case Mass: out = Value(d.more().mass); break;
            case GravityScale: out = Value(d.more().gravity_scale); break;
            case Freeze: out = Value(d.more().freeze); break;
            case Sleeping: out = Value(live.motion().sleeping); break;
            //Godot: radians
            case FloorMaxAngle: out = Value(radians(d.more().floor_max_angle)); break;
            case Monitoring: out = Value(d.more().monitoring); break;
            case Disabled: out = Value(d.more().disabled); break;
            case CollisionLayer: out = Value(jetscript::Int(d.more().collision_layer)); break;
            case CollisionMask: out = Value(jetscript::Int(d.more().collision_mask)); break;
            case Friction: out = Value(d.more().friction); break;
            case Bounce: out = Value(d.more().bounce); break;
            case Emitting: out = Value(d.more().emitting); break;
            case Amount: out = Value(jetscript::Int(d.more().amount)); break;
            case Lifetime: out = Value(d.more().lifetime); break;
            case OneShot: out = Value(d.more().one_shot); break;
            case Explosiveness: out = Value(d.more().explosiveness); break;
            case LifetimeRandomness: out = Value(d.more().lifetime_randomness); break;
            case Direction: out = Value(fromVec(d.more().direction)); break;
            case Spread: out = Value(d.more().spread); break;
            case Gravity: out = Value(fromVec(d.more().gravity)); break;
            case InitialVelocityMin: out = Value(d.more().velocityMin); break;
            case InitialVelocityMax: out = Value(d.more().velocityMax); break;
            case DampingMin: out = Value(d.more().damping_min); break;
            case DampingMax: out = Value(d.more().damping_max); break;
            case Position: out = is_control(d.type) ? Value(to2(d.position)) : Value(fromVec(d.position)); break;
            case Rotation: out = Value(jetscript::Vector3{radians(d.rotation.x), radians(d.rotation.y), radians(d.rotation.z)}); break;
            case RotationDegrees: out = Value(fromVec(d.rotation)); break;
            case Scale: out = Value(fromVec(d.scale)); break;
            case Visible: out = Value(d.visible); break;
            case GlobalPosition: out = Value(fromVec(globalOf(runtime_->nodes_, index).origin)); break;
            case MeshColor: out = Value(toColor(d.color)); break;
            case Fov: out = Value(d.more().fov); break;
            case Near: out = Value(d.more().near); break;
            case Far: out = Value(d.more().far); break;
            case Current: out = Value(d.more().current); break;
            case LightColor: out = Value(toColor(d.more().light_color)); break;
            case LightEnergy: out = Value(d.more().energy); break;
            case LensFlare: out = Value(d.more().lens_flare); break;
            case BackgroundColor: out = Value(toColor(d.more().background)); break;
            case AmbientColor: out = Value(toColor(d.more().ambient)); break;
            case FogEnabled: out = Value(d.more().fog_enabled); break;
            case FogDepthBegin: out = Value(d.more().fog_begin); break;
            case FogDepthEnd: out = Value(d.more().fog_end); break;
            case CrtScanlines: out = Value(d.more().crt); break;
            case CrtIntensity: out = Value(d.more().crt_intensity / 255.0f); break;
            case CelShading: out = Value(d.more().cel_shading); break;
            //cel_bits 3..6 drop that many low lighting bits: 32 to 4 bands
            case CelShadingBands: out = Value(jetscript::Int(256 >> d.more().cel_bits)); break;
            case Fxaa: out = Value(d.more().fxaa); break;
            case Bloom: out = Value(d.more().bloom); break;
            case Pixelate: out = Value(d.more().pixelate); break;
            case ChromaticAberration: out = Value(d.more().chromatic); break;
            case MotionBlur: out = Value(d.more().motion_blur); break;
            //stored in cm
            case VisibilityRangeBegin: out = Value(d.visibility_begin / 100.0f); break;
            case VisibilityRangeBeginMargin: out = Value(d.visibility_begin_margin / 100.0f); break;
            case VisibilityRangeEnd: out = Value(d.visibility_end / 100.0f); break;
            case VisibilityRangeEndMargin: out = Value(d.visibility_end_margin / 100.0f); break;
            case VisibilityRangeFadeMode: out = Value(jetscript::Int(d.visibility_fade ? 1 : 0)); break;
            //stored in tenths
            case LodBias: out = Value(d.lod_bias / 10.0f); break;
            case MeshAlpha: out = Value(d.alpha); break;
            case UvOffset: out = Value(jetscript::Vector3{d.uv_offset[0], d.uv_offset[1], 0}); break;
            case UvScale: out = Value(jetscript::Vector3{d.uv_scale[0], d.uv_scale[1], 1}); break;
            case PerspectiveCorrect: out = Value(d.perspective); break;
            //Godot: 0 nearest, 1 linear
            case TextureFilter: out = Value(jetscript::Int(d.bilinear ? 1 : 0)); break;
            case MeshShading: out = Value(jetscript::Int(d.shading)); break;
            case WaterMirrorPoint: out = Value(fromVec(d.more().water_point)); break;
            case BlendMode: out = Value(jetscript::Int(d.blend_mode)); break;
            case Text: out = Value(d.more().text); break;
            case Size: out = Value(to2(d.more().size)); break;
            case Frame: out = Value(jetscript::Int(d.frame)); break;
            case Hframes: out = Value(jetscript::Int(d.hframes)); break;
            case Vframes: out = Value(jetscript::Int(d.vframes)); break;
            case FlipH: out = Value(d.flip_h); break;
            case FlipV: out = Value(d.flip_v); break;
            case PixelSize: out = Value(d.pixel_size); break;
            case Modulate: out = Value(toColor(d.color)); break;
            case WaitTime: out = Value(d.more().lifetime); break;
            case Autostart: out = Value(d.more().autoplay); break;
            case Paused: out = Value(d.more().paused); break;
            case SpeedScale: out = Value(d.more().speed_scale); break;
            case Autoplay: out = Value(d.more().animation); break;
            case PlaybackDefaultBlendTime: out = Value(d.more().default_blend); break;
            case CurrentAnimation: case CurrentAnimationPosition: case CurrentAnimationLength:{
                //Godot: the animation playing (or paused partway), "" otherwise.
                const auto& e = d.more();
                const jetstudio::Animation* a = e.playerCurrent >= 0 ? &e.playerAnimations[size_t(e.playerCurrent)] : nullptr;
                const bool current = a && (e.playing || (e.animTime > 0 && e.animTime < a->length));

                if(p == CurrentAnimation) out = Value(current ? std::string_view(a->name) : std::string_view());
                else if(p == CurrentAnimationPosition) out = Value(a ? e.animTime : 0.0f);
                else out = Value(a ? a->length : 0.0f);
                break;
            }
            case TimeLeft: out = Value(d.more().playing ? std::max(live.cycle, 0.0f) : 0.0f); break;
        }

        return Status::Ok;
    }

    Status ScriptHost::setProperty(ObjectId id, int p, const Value& v, std::string& error){
        if(!runtime_ || id == InputId || id == TreeId || !scenePath(id).empty()) return Status::NotFound;

        const int index = runtime_->indexOf(id);

        if(index < 0 || runtime_->nodes_[index].freed){ error = "Attempt to access a previously freed instance."; return Status::Error; }
        auto& live = runtime_->nodes_[index];
        auto& d = live.d;

        if(p < 0 || p >= PropertyCount || !hasProperty(d.type, p)) return Status::NotFound;

        auto expect = [&](Type type){
            const bool ok = v.type() == type || (type == Type::Float && v.type() == Type::Int) || (type == Type::Bool && v.type() == Type::Int);

            if(!ok) error = std::string("Invalid assignment of property '") + property_names[p] + "' with value of type '"
                + jetscript::type_name(v.type()) + "' (expected '" + jetscript::type_name(type) + "').";
            return ok;
        };

        auto vector = [&](Vec3& target, float bound, float factor = 1){
            if(!expect(Type::Vector3)) return false;

            const Vec3 value = toVec(v.asVector3()) * factor;

            if(!value.finite() || std::abs(value.x) > bound || std::abs(value.y) > bound || std::abs(value.z) > bound){
                error = std::string("Value of '") + property_names[p] + "' is not finite or out of range.";
                return false;
            }

            target = value;
            return true;
        };

        //controls: Vector2 like Godot, or a Vector3 whose z is ignored (scripts written before Vector2).
        auto plane = [&](Vec3& target, float bound){
            Vec3 value;

            if(v.type() == Type::Vector3) value = toVec(v.asVector3());
            else if(expect(Type::Vector2)) value = {v.asVector2().x, v.asVector2().y, 0};
            else return false;

            if(!value.finite() || std::abs(value.x) > bound || std::abs(value.y) > bound){
                error = std::string("Value of '") + property_names[p] + "' is not finite or out of range.";
                return false;
            }

            target = {value.x, value.y, 0};
            error.clear();
            return true;
        };

        auto number = [&](float& target, float low, float high){
            if(!expect(Type::Float)) return false;

            const float value = v.asReal();

            if(!std::isfinite(value)){ error = std::string("Value of '") + property_names[p] + "' is not finite."; return false; }
            target = std::clamp(value, low, high);
            return true;
        };

        auto layers = [&](uint32_t& target){
            if(v.type() != Type::Int || v.asInt() < 0 || v.asInt() > 0xffffffffLL){
                error = std::string("'") + property_names[p] + "' must be an int bitmask (layers 1-32).";
                return false;
            }

            target = uint32_t(v.asInt());
            return true;
        };

        if(isNode2d(d.type)){
            jetscript::Vector2 w;
            auto vector2 = [&](float bound){
                if(v.type() == Type::Vector3) w = {v.asVector3().x, v.asVector3().y};
                else if(expect(Type::Vector2)) w = v.asVector2();
                else return false;

                if(!std::isfinite(w.x) || !std::isfinite(w.y) || std::abs(w.x) > bound || std::abs(w.y) > bound){
                    error = std::string("Value of '") + property_names[p] + "' is not finite or out of range.";
                    return false;
                }

                return true;
            };

            bool done = true, ok = true;

            switch(p){
                case Position: ok = vector2(100000); if(ok){ d.position.x = w.x; d.position.y = w.y; } break;
                case Rotation:{
                    float radiansValue = 0;
                    ok = number(radiansValue, -1e6f, 1e6f);

                    if(ok) d.rotation.z = radiansValue * 180.0f / Pi;

                    break;
                }
                case RotationDegrees: ok = number(d.rotation.z, -1e6f, 1e6f); break;
                case Scale:
                    ok = vector2(1000);

                    if(ok && (std::abs(w.x) < 0.001f || std::abs(w.y) < 0.001f)){ error = "Scale components must not be zero."; ok = false; }

                    if(ok){ d.scale.x = w.x; d.scale.y = w.y; }
                    break;
                case GlobalPosition:
                    ok = vector2(100000);

                    if(ok){
                        const Vec3 local = parentGlobal2D(runtime_->nodes_, index).inverse().xform({w.x, w.y, 0});
                        d.position.x = local.x;
                        d.position.y = local.y;
                    }
                    break;
                case ZIndex:
                    ok = v.type() == Type::Int && v.asInt() >= -4096 && v.asInt() <= 4096;

                    if(!ok) error = "z_index must be an int between -4096 and 4096.";
                    else d.z_index = int16_t(v.asInt());
                    break;
                case Centered: ok = expect(Type::Bool); if(ok) d.centered = v.truthy(); break;
                case Offset: ok = vector2(100000); if(ok){ d.offset[0] = w.x; d.offset[1] = w.y; } break;
                case AnimationName:{
                    ok = expect(Type::String);

                    if(!ok) break;

                    //switching keeps it playing (from the new animation's start) or stopped, as in Godot.
                    auto& e = d.extras();
                    const bool wasPlaying = e.playing;
                    e.playing = false;
                    ok = runtime_->playAnimation(live, v.asString());

                    if(!ok) error = "There is no animation with name '" + std::string(v.asString()) + "'.";

                    e.playing = ok && wasPlaying;
                    break;
                }
                case SpeedScale: ok = number(d.extras().speed_scale, -100, 100); break;
                case Zoom:
                    ok = vector2(100);

                    if(ok && (w.x < 0.01f || w.y < 0.01f)){ error = "Camera2D zoom must be positive."; ok = false; }

                    if(ok){ d.extras().zoom[0] = w.x; d.extras().zoom[1] = w.y; }
                    break;
                case Enabled: ok = expect(Type::Bool); if(ok) d.extras().current = v.truthy(); break;
                case Velocity: case LinearVelocity:
                    ok = vector2(100000);

                    if(ok) live.editMotion().velocity = {w.x, w.y, 0};

                    if(ok && p == LinearVelocity) runtime_->wake(live);

                    break;
                case AngularVelocity:{
                    float spin = 0;
                    ok = number(spin, -1000, 1000);

                    if(ok){ live.editMotion().angular = {0, 0, spin}; runtime_->wake(live); }
                    break;
                }
                case OneWayCollision: ok = expect(Type::Bool); if(ok) d.extras().oneWay = v.truthy(); runtime_->physics_->built = false; break;
                case TileSize:
                    ok = vector2(MaxTextureSide);

                    if(ok && (std::trunc(w.x) < 1 || std::trunc(w.y) < 1)){ error = "tile_size must be at least (1, 1)."; ok = false; }

                    if(ok){
                        d.extras().tile_size[0] = uint16_t(w.x);
                        d.extras().tile_size[1] = uint16_t(w.y);
                        runtime_->physics_->built = false;
                    }
                    break;
                case CollisionEnabled:
                    ok = expect(Type::Bool);

                    if(ok){
                        d.extras().collision_enabled = v.truthy();
                        runtime_->collectPhysics();
                    }
                    break;
                default: done = false;
            }

            if(done) return ok ? Status::Ok : Status::Error;
        }

        bool ok = true;

        switch(p){
            case Name: error = "Property 'name' is read-only in JetScript."; return Status::Error;
            case Velocity: ok = vector(live.editMotion().velocity, 1000); break;
            case LinearVelocity: ok = vector(live.editMotion().velocity, 1000); if(ok) runtime_->wake(live); break;
            case AngularVelocity: ok = vector(live.editMotion().angular, 1000); if(ok) runtime_->wake(live); break;
            case Mass: ok = number(d.extras().mass, 0.001f, 100000); break;
            case GravityScale: ok = number(d.extras().gravity_scale, -100, 100); break;
            case Freeze: ok = expect(Type::Bool); if(ok){ d.extras().freeze = v.truthy(); runtime_->wake(live); } break;
            case Sleeping: ok = expect(Type::Bool); if(ok){ live.editMotion().sleeping = v.truthy(); live.editMotion().stillTime = 0; } break;
            case FloorMaxAngle:{
                float angle = 0;
                ok = number(angle, 0, radians(89));

                if(ok) d.extras().floor_max_angle = degrees(angle);

                break;
            }
            case Monitoring: ok = expect(Type::Bool); if(ok) d.extras().monitoring = v.truthy(); break;
            case Disabled: ok = expect(Type::Bool); if(ok) d.extras().disabled = v.truthy(); runtime_->physics_->built = false; break;
            case CollisionLayer: ok = layers(d.extras().collision_layer); runtime_->physics_->built = false; break;
            case CollisionMask: ok = layers(d.extras().collision_mask); runtime_->physics_->built = false; break;
            case Friction: ok = number(d.extras().friction, 0, 100); break;
            case Bounce: ok = number(d.extras().bounce, 0, 1); break;
            case Emitting:
                ok = expect(Type::Bool);

                //a new cycle, as in Godot
                if(ok && v.truthy() && !d.more().emitting){ live.cycle = 0; live.emitted = 0; }

                if(ok) d.extras().emitting = v.truthy();

                break;
            case Amount:
                if(v.type() != Type::Int || v.asInt() < 1 || v.asInt() > MaxParticles){
                    error = "'amount' must be an int between 1 and 200."; ok = false;
                } else {
                    d.extras().amount = uint16_t(v.asInt());
                }
                break;
            case Lifetime: ok = number(d.extras().lifetime, 0.01f, 600); break;
            case OneShot: ok = expect(Type::Bool); if(ok) d.extras().one_shot = v.truthy(); break;
            case WaitTime: ok = number(d.extras().lifetime, 0.001f, 100000); break;
            case Autostart: ok = expect(Type::Bool); if(ok) d.extras().autoplay = v.truthy(); break;
            case Paused: ok = expect(Type::Bool); if(ok) d.extras().paused = v.truthy(); break;
            case SpeedScale: ok = number(d.extras().speed_scale, -100, 100); break;
            case Autoplay: ok = expect(Type::String); if(ok) d.extras().animation = std::string(v.asString()); break;
            case PlaybackDefaultBlendTime: ok = number(d.extras().default_blend, 0, 60); break;
            case CurrentAnimation:
                ok = expect(Type::String);

                if(ok && v.asString().empty()) runtime_->stopPlayer(live, true);
                else if(ok && !runtime_->playPlayer(live, v.asString(), 1, false)){
                    error = "Animation not found: '" + std::string(v.asString()) + "'.";
                    ok = false;
                }
                break;
            case CurrentAnimationPosition: case CurrentAnimationLength:
                error = std::string("Property '") + property_names[p] + "' is read-only.";
                return Status::Error;
            case TimeLeft: error = "Property 'time_left' is read-only."; return Status::Error;
            case Explosiveness: ok = number(d.extras().explosiveness, 0, 1); break;
            case LifetimeRandomness: ok = number(d.extras().lifetime_randomness, 0, 1); break;
            case Direction: ok = vector(d.extras().direction, 1000); break;
            case Spread: ok = number(d.extras().spread, 0, 180); break;
            case Gravity: ok = vector(d.extras().gravity, 1000); break;
            case InitialVelocityMin: ok = number(d.extras().velocityMin, 0, 1000); break;
            case InitialVelocityMax: ok = number(d.extras().velocityMax, 0, 1000); break;
            case DampingMin: ok = number(d.extras().damping_min, 0, 1000); break;
            case DampingMax: ok = number(d.extras().damping_max, 0, 1000); break;
            case Position: ok = is_control(d.type) ? plane(d.position, 10000) : vector(d.position, 10000); break;
            case Rotation: ok = vector(d.rotation, 1e6f, 180.0f / Pi); break;
            case RotationDegrees: ok = vector(d.rotation, 1e6f); break;
            case Scale:{
                Vec3 s;
                ok = vector(s, 1000);

                if(ok && (std::abs(s.x) < 0.001f || std::abs(s.y) < 0.001f || std::abs(s.z) < 0.001f)){
                    error = "Scale components must not be zero."; ok = false;
                }

                if(ok) d.scale = s;

                break;
            }
            case Visible: ok = expect(Type::Bool); if(ok) d.visible = v.truthy(); break;
            case GlobalPosition:{
                Vec3 global;
                ok = vector(global, 10000);

                if(ok) d.position = parentGlobalOf(runtime_->nodes_, index).inverse().xform(global);

                break;
            }
            case MeshColor: ok = expect(Type::Color); if(ok) d.color = fromColor(v.asColor()); break;
            case Fov: ok = number(d.extras().fov, 1, 179); break;
            case Near: ok = number(d.extras().near, 0.001f, std::max(0.001f, d.extras().far * 0.999f)); break;
            case Far: ok = number(d.extras().far, d.extras().near * 1.001f, 10000); break;
            case Current:
                ok = expect(Type::Bool);

                if(ok && v.truthy()) for(auto& n : runtime_->nodes_) if(n.d.type == NodeType::Camera3D) n.d.extras().current = false;

                if(ok) d.extras().current = v.truthy();

                break;
            case LightColor: ok = expect(Type::Color); if(ok) d.extras().light_color = fromColor(v.asColor()); break;
            case LightEnergy: ok = number(d.extras().energy, 0, 16); break;
            case LensFlare: ok = expect(Type::Bool); if(ok) d.extras().lens_flare = v.truthy(); break;
            case BackgroundColor: ok = expect(Type::Color); if(ok) d.extras().background = fromColor(v.asColor()); break;
            case AmbientColor: ok = expect(Type::Color); if(ok) d.extras().ambient = fromColor(v.asColor()); break;
            case FogEnabled: ok = expect(Type::Bool); if(ok) d.extras().fog_enabled = v.truthy(); break;
            case FogDepthBegin: ok = number(d.extras().fog_begin, 0, 6000); break;
            case FogDepthEnd: ok = number(d.extras().fog_end, 0.01f, 6000); break;
            case CrtScanlines: case CelShading: case Fxaa: case Bloom: case Pixelate: case ChromaticAberration: case MotionBlur:{
                ok = expect(Type::Bool);
                bool* target[] = {&d.extras().crt, nullptr, &d.extras().cel_shading, nullptr, &d.extras().fxaa, &d.extras().bloom,
                                  &d.extras().pixelate, &d.extras().chromatic, &d.extras().motion_blur};

                if(ok) *target[p - CrtScanlines] = v.truthy();

                break;
            }
            case CrtIntensity:{
                float intensity = 0;
                ok = number(intensity, 0, 1);

                if(ok) d.extras().crt_intensity = uint8_t(std::lround(intensity * 255));

                break;
            }
            case CelShadingBands:{
                const jetscript::Int bands = v.type() == Type::Int ? v.asInt() : 0;

                if(bands != 4 && bands != 8 && bands != 16 && bands != 32){
                    error = "'cel_shading_bands' must be 4, 8, 16 or 32.";
                    return Status::Error;
                }

                //4 bands drop 6 bits, 32 drop 3
                d.extras().cel_bits = uint8_t(bands == 4 ? 6 : bands == 8 ? 5 : bands == 16 ? 4 : 3);
                break;
            }
            case VisibilityRangeBegin: case VisibilityRangeBeginMargin: case VisibilityRangeEnd: case VisibilityRangeEndMargin:{
                //cm in 16 bits: up to 655 m, beyond the camera's far limit anyway
                float metres = 0;
                ok = number(metres, 0, 655.35f);
                uint16_t* target[] = {&d.visibility_begin, &d.visibility_begin_margin, &d.visibility_end, &d.visibility_end_margin};

                if(ok) *target[p - VisibilityRangeBegin] = uint16_t(std::lround(metres * 100));

                break;
            }
            case VisibilityRangeFadeMode:
                //Godot's DISABLED, SELF, DEPENDENCIES: the last one fades the node itself too
                if(v.type() != Type::Int || v.asInt() < 0 || v.asInt() > 2){
                    error = "'visibility_range_fade_mode' must be VISIBILITY_RANGE_FADE_DISABLED, _SELF or _DEPENDENCIES.";
                    return Status::Error;
                }

                d.visibility_fade = v.asInt() != 0;
                break;
            case MeshAlpha: ok = number(d.alpha, 0, 1); break;
            case LodBias:{
                float bias = 1;
                ok = number(bias, 0.1f, 25.5f);

                if(ok) d.lod_bias = uint8_t(std::lround(bias * 10));

                break;
            }
            case UvOffset: case UvScale:{
                //only x and y are used. Godot's uv1_offset/uv1_scale are Vector3 too.
                Vec3 uv;
                ok = vector(uv, 1000);
                float* target = p == UvOffset ? d.uv_offset : d.uv_scale;

                if(ok){ target[0] = uv.x; target[1] = uv.y; }
                break;
            }
            case PerspectiveCorrect: ok = expect(Type::Bool); if(ok) d.perspective = v.truthy(); break;
            case Text:
                ok = expect(Type::String);

                if(ok && v.asString().size() > MaxText){ error = "Label text is limited to 512 bytes."; ok = false; }

                if(ok) d.extras().text = std::string(v.asString());

                break;
            case Size:{
                Vec3 size;
                ok = plane(size, 4096);

                if(ok && (size.x < 0 || size.y < 0)){ error = "Size must not be negative."; ok = false; }

                if(ok) d.extras().size = size;

                break;
            }
            case TextureFilter:
                ok = v.type() == Type::Int && (v.asInt() == 0 || v.asInt() == 1);

                if(!ok) error = "texture_filter must be 0 (nearest) or 1 (linear).";
                else d.bilinear = v.asInt() == 1;
                break;
            case WaterMirrorPoint:{
                Vec3 point;
                ok = vector(point, 100000);

                if(ok) d.extras().water_point = point;

                break;
            }
            case MeshShading:
                ok = v.type() == Type::Int && v.asInt() >= 0 && v.asInt() <= jetscript::Int(Shading::Multiply);

                if(!ok) error = "'shading' must be one of the MeshInstance3D.SHADING_* constants.";
                else d.shading = Shading(v.asInt());
                break;
            case BlendMode:
                ok = v.type() == Type::Int && v.asInt() >= 0 && v.asInt() <= jetscript::Int(CanvasBlend::Multiply);

                if(!ok) error = "'blend_mode' must be CanvasItemMaterial.BLEND_MODE_MIX, _ADD, _SUB or _MUL (premultiplied alpha is not supported).";
                else d.blend_mode = CanvasBlend(v.asInt());
                break;
            case Frame:{
                const jetscript::Int frames = jetscript::Int(d.hframes) * d.vframes;
                ok = v.type() == Type::Int && v.asInt() >= 0 && v.asInt() < frames;

                if(!ok) error = "Index p_frame = " + v.to_string() + " is out of bounds (vframes * hframes = " + std::to_string(frames) + ").";
                else d.frame = uint16_t(v.asInt());
                break;
            }
            case Hframes: case Vframes:{
                ok = v.type() == Type::Int && v.asInt() >= 1 && v.asInt() <= 256;

                if(!ok){ error = std::string(property_names[p]) + " must be an int between 1 and 256."; break; }
                (p == Hframes ? d.hframes : d.vframes) = uint16_t(v.asInt());

                //as Godot does
                if(d.frame >= d.hframes * d.vframes) d.frame = 0;

                break;
            }
            case FlipH: ok = expect(Type::Bool); if(ok) d.flip_h = v.truthy(); break;
            case FlipV: ok = expect(Type::Bool); if(ok) d.flip_v = v.truthy(); break;
            case PixelSize: ok = number(d.pixel_size, 0.0001f, 100); break;
            case Modulate: ok = expect(Type::Color); if(ok) d.color = fromColor(v.asColor()); break;
        }

        return ok ? Status::Ok : Status::Error;
    }

    // Godot's TileMapLayer methods. Map coordinates are Vector2i in Godot: here Vector2s, floored to whole cells.
    Status ScriptHost::tileCall(int index, int m, const Value* args, int count, Value& result, std::string& error){
        auto& live = runtime_->nodes_[size_t(index)];
        const NodeDesc& d = live.d;
        const NodeExtras& e = d.more();
        const int tw = std::max<int>(1, e.tile_size[0]), th = std::max<int>(1, e.tile_size[1]);
        //tiles per row of the atlas; 0 without a texture
        const int columns = d.texture >= 0 ? runtime_->description_.textures[size_t(d.texture)].width / tw : 0;
        const int rows = d.texture >= 0 ? runtime_->description_.textures[size_t(d.texture)].height / th : 0;

        auto vector = [&](int i, float& x, float& y, const char* what){
            if(i >= count || (args[i].type() != Type::Vector2 && args[i].type() != Type::Vector3)){
                error = std::string("Invalid argument for '") + methodNames[m] + "': expected Vector2i " + what + ".";
                return false;
            }

            x = args[i].type() == Type::Vector2 ? args[i].asVector2().x : args[i].asVector3().x;
            y = args[i].type() == Type::Vector2 ? args[i].asVector2().y : args[i].asVector3().y;

            if(!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1e7f || std::abs(y) > 1e7f){
                error = std::string("Invalid argument for '") + methodNames[m] + "': the vector is not finite.";
                return false;
            }

            return true;
        };
        auto coords = [&](int i, int& x, int& y){
            float fx, fy;

            if(!vector(i, fx, fy, "coords")) return false;

            x = int(std::floor(fx));
            y = int(std::floor(fy));
            return true;
        };
        auto integer = [&](int i, jetscript::Int& out){
            if(i >= count || args[i].type() != Type::Int){
                error = std::string("Invalid argument for '") + methodNames[m] + "': expected int.";
                return false;
            }

            out = args[i].asInt();
            return true;
        };
        auto cellVector = [](int x, int y){ return Value(jetscript::Vector2{float(x), float(y)}); };
        //a cell changed: the collision rectangles are made again
        auto touched = [&](){
            if(e.collision_enabled && !e.tileCollision.empty()) runtime_->physics_->built = false;
        };

        switch(m){
            case SetCell:{
                //set_cell(coords, source_id = -1, atlas_coords = Vector2i(-1, -1), alternative_tile = 0): source -1 or atlas -1 erases.
                int x, y, ax = -1, ay = -1;
                jetscript::Int source = -1, alternative = 0;

                if(!coords(0, x, y) || (count > 1 && !integer(1, source)) || (count > 3 && !integer(3, alternative))) return Status::Error;

                if(count > 2 && !coords(2, ax, ay)) return Status::Error;

                uint16_t cell = EmptyCell;

                if(source >= 0 && ax >= 0 && ay >= 0){
                    if(source != 0){ error = "set_cell(): a TileMapLayer's TileSet has one atlas, source_id 0."; return Status::Error; }

                    if(alternative < 0 || (alternative & ~jetscript::Int(TileFlags))){
                        error = "set_cell(): alternative_tile must be 0 or TileSetAtlasSource.TRANSFORM_FLIP_H / _FLIP_V / _TRANSPOSE flags.";
                        return Status::Error;
                    }

                    if(ax >= columns || ay >= rows || ay * columns + ax > TileIndexMask){
                        error = "set_cell(): atlas_coords (" + std::to_string(ax) + ", " + std::to_string(ay) + ") is not a tile of the TileSet.";
                        return Status::Error;
                    }

                    cell = uint16_t(ay * columns + ax) | uint16_t(alternative);
                }

                if(!live.d.extras().setCell(x, y, cell)){
                    error = "set_cell(): the layer would be larger than 4096 cells on a side or 65536 cells in all.";
                    return Status::Error;
                }

                touched();
                return Status::Ok;
            }
            case EraseCell:{
                int x, y;

                if(!coords(0, x, y)) return Status::Error;

                live.d.extras().setCell(x, y, EmptyCell);
                touched();
                return Status::Ok;
            }
            case ClearCells:{
                auto& extras = live.d.extras();
                extras.cells.reset();
                extras.cellsW = extras.cellsH = 0;
                touched();
                return Status::Ok;
            }
            case GetCellSourceId: case GetCellAtlasCoords: case GetCellAlternativeTile:{
                int x, y;

                if(!coords(0, x, y)) return Status::Error;

                const uint16_t cell = e.cellAt(x, y);
                const int tile = cell & TileIndexMask;

                if(m == GetCellSourceId) result = Value(jetscript::Int(cell == EmptyCell ? -1 : 0));
                else if(m == GetCellAtlasCoords) result = cell == EmptyCell || !columns ? cellVector(-1, -1) : cellVector(tile % columns, tile / columns);
                else result = Value(jetscript::Int(cell == EmptyCell ? -1 : cell & TileFlags));

                return Status::Ok;
            }
            case GetUsedCells: case GetUsedCellsById:{
                //get_used_cells_by_id(source_id = -1, atlas_coords = Vector2i(-1, -1), alternative_tile = -1): -1 matches any.
                jetscript::Int source = -1, alternative = -1;
                int ax = -1, ay = -1;

                if(m == GetUsedCellsById && ((count > 0 && !integer(0, source)) || (count > 1 && !coords(1, ax, ay))
                    || (count > 2 && !integer(2, alternative)))) return Status::Error;

                result = Value::newArray();

                if(!e.cells || source > 0) return Status::Ok;

                for(int y = 0; y < e.cellsH; ++y)
                    for(int x = 0; x < e.cellsW; ++x){
                        const uint16_t cell = (*e.cells)[size_t(y) * e.cellsW + size_t(x)];
                        const int tile = cell & TileIndexMask;

                        if(cell == EmptyCell || (ax >= 0 && ay >= 0 && (!columns || tile != ay * columns + ax))
                            || (alternative >= 0 && (cell & TileFlags) != alternative)) continue;

                        result.arrayPush(cellVector(e.cellsX + x, e.cellsY + y));
                    }

                return Status::Ok;
            }
            case LocalToMap:{
                float x, y;

                if(!vector(0, x, y, "local_position")) return Status::Error;

                result = cellVector(int(std::floor(x / tw)), int(std::floor(y / th)));
                return Status::Ok;
            }
            case MapToLocal:{
                int x, y;

                if(!coords(0, x, y)) return Status::Error;

                //the cell's centre, as in Godot
                result = Value(jetscript::Vector2{(float(x) + 0.5f) * tw, (float(y) + 0.5f) * th});
                return Status::Ok;
            }
            case GetSurroundingCells:{
                int x, y;

                if(!coords(0, x, y)) return Status::Error;

                //Godot's order for square tiles: right, bottom, left, top
                result = Value::newArray();
                result.arrayPush(cellVector(x + 1, y));
                result.arrayPush(cellVector(x, y + 1));
                result.arrayPush(cellVector(x - 1, y));
                result.arrayPush(cellVector(x, y - 1));
                return Status::Ok;
            }
        }

        return Status::NotFound;
    }

    Status ScriptHost::callMethod(ObjectId id, int m, const Value* args, int count, Value& result, std::string& error){
        result = Value();

        if(!runtime_){ error = "No running scene."; return Status::Error; }
        auto argString = [&](int i, std::string_view& out){
            if(i >= count || args[i].type() != Type::String){
                error = std::string("Invalid argument for '") + methodNames[m] + "': expected String.";
                return false;
            }

            out = args[i].asString();
            return true;
        };

        if(isTween(id)) return tweenCall(id, m, args, count, result, error);

        if(id == TreeId){
            if(m == CreateTween){
                result = Value::object(runtime_->create_tween(0));

                if(result.isNil()){ error = "Too many tweens at once (at most 256)."; return Status::Error; }
                return Status::Ok;
            }

            //returns OK (0) or ERR_CANT_OPEN (19), as in Godot
            if(m == ChangeSceneToFile){
                std::string_view path;

                if(!argString(0, path)) return Status::Error;

                const bool ok = runtime_->changeScene(path);

                if(!ok) runtime_->log("change_scene_to_file(): the package has no scene \"" + std::string(path) + "\".", true);

                result = Value(jetscript::Int(ok ? 0 : 19));
                return Status::Ok;
            }

            if(m == ReloadCurrentScene){
                result = Value(jetscript::Int(runtime_->changeScene(runtime_->current_scene()) ? 0 : 19));
                return Status::Ok;
            }

            return Status::NotFound;
        }

        if(!scenePath(id).empty()){
            if(m != Instantiate) return Status::NotFound;

            const uint32_t root = runtime_->instantiate(scenePath(id), error);

            if(!root) return Status::Error;

            result = Value::object(root);
            return Status::Ok;
        }

        if(id == InputId){
            if(m < IsActionPressed || m > GetAxis) return Status::NotFound;

            auto bit = [&](int i, uint32_t& out){
                std::string_view name;

                if(!argString(i, name)) return false;

                const int index = runtime_->actionIndex(name);
                out = index >= 0 ? 1u << index : 0;

                if(!out) error = "The InputMap action \"" + std::string(name) + "\" does not exist.";

                return out != 0;
            };

            uint32_t a = 0, b = 0;

            if(!bit(0, a) || (m == GetAxis && !bit(1, b))) return Status::Error;

            const uint32_t now = runtime_->input_;
            const uint32_t before = runtime_->inPhysics_ ? runtime_->physicsPreviousInput_ : runtime_->previousInput_;

            switch(m){
                case IsActionPressed: result = Value((now & a) != 0); break;
                case IsActionJustPressed: result = Value((now & a) && !(before & a)); break;
                case IsActionJustReleased: result = Value(!(now & a) && (before & a)); break;
                case GetAxis: result = Value(float((now & b) ? 1 : 0) - float((now & a) ? 1 : 0)); break;
            }

            return Status::Ok;
        }

        auto& nodes = runtime_->nodes_;
        const int index = runtime_->indexOf(id);

        if(index < 0 || nodes[index].freed){ error = "Attempt to call a method on a previously freed instance."; return Status::Error; }
        auto& node = nodes[index];

        if(m < 0 || m >= MethodCount || !nodeHasMethod(node.d.type, m)) return Status::NotFound;

        if(m >= SetCell && m <= GetSurroundingCells) return tileCall(index, m, args, count, result, error);

        auto object = [&](int i){ return Value::object(nodes[i].d.id); };

        if(isNode2d(node.d.type) && (m == Translate || m == LookAt)){
            if(count < 1 || args[0].type() != Type::Vector2){
                error = std::string("Invalid argument for '") + methodNames[m] + "': expected Vector2.";
                return Status::Error;
            }

            const auto target = args[0].asVector2();

            if(!std::isfinite(target.x) || !std::isfinite(target.y)){
                error = std::string("Invalid argument for '") + methodNames[m] + "': the vector is not finite.";
                return Status::Error;
            }

            if(m == Translate){
                const float x = node.d.position.x + target.x, y = node.d.position.y + target.y;

                if(!std::isfinite(x) || !std::isfinite(y)){ error = "Resulting position is not finite."; return Status::Error; }

                node.d.position.x = x;
                node.d.position.y = y;
                return Status::Ok;
            }

            //look_at(): +x towards the point, whatever the parents' rotation.
            const Transform parent = parentGlobal2D(nodes, index);
            const Vec3 here = global2D(nodes, index).origin;
            const float angle = std::atan2(target.y - here.y, target.x - here.x);
            const float parentAngle = std::atan2(parent.basis.m[1][0], parent.basis.m[0][0]);
            node.d.rotation.z = (angle - parentAngle) * 180.0f / Pi;
            return Status::Ok;
        }

        auto find_child = [&](int parent, std::string_view name){
            for(int child : nodes[parent].children) if(!nodes[child].freed && nodes[child].d.name == name) return child;

            return -1;
        };

        auto resolve = [&](std::string_view path){
            int current = index;
            size_t start = 0;

            if(!path.empty() && path[0] == '/'){
                //absolute: "/root/World/Child" or "/World/Child".
                path.remove_prefix(1);

                if(path.substr(0, 4) == "root" && (path.size() == 4 || path[4] == '/')) path.remove_prefix(std::min<size_t>(path.size(), 5));

                const size_t end = path.find('/');
                current = -1;

                if(path.substr(0, end) == nodes[0].d.name) current = 0;
                else
                    for(size_t i = 0; i < nodes.size(); ++i)
                        //"/root/Game"
                        if(nodes[i].d.id >= AutoloadIdBase && nodes[i].d.name == path.substr(0, end)) current = int(i);

                if(current < 0) return -1;

                start = end == std::string_view::npos ? path.size() : end + 1;
            }

            while(start < path.size()){
                size_t end = path.find('/', start);

                if(end == std::string_view::npos) end = path.size();

                const auto part = path.substr(start, end - start);

                if(part == "..") current = nodes[current].parent;
                else if(!part.empty() && part != ".") current = find_child(current, part);

                if(current < 0 || nodes[current].freed) return -1;

                start = end + 1;
            }

            return current;
        };

        auto number = [&](int i, float& out){
            if(i >= count || !args[i].isNumber() || !std::isfinite(args[i].asReal())){
                error = std::string("Invalid argument for '") + methodNames[m] + "': expected a finite number.";
                return false;
            }

            out = args[i].asReal();
            return true;
        };

        auto rotate = [&](Vec3 axis){
            float angle;

            if(!number(0, angle)) return false;

            const Vec3 r = node.d.rotation;
            const Basis current = Basis::from_euler({radians(r.x), radians(r.y), radians(r.z)});
            const Vec3 e = (Basis::axisAngle(axis, angle) * current).euler();
            node.d.rotation = {degrees(e.x), degrees(e.y), degrees(e.z)};
            return true;
        };

        switch(m){
            case GetNode: case GetNodeOrNull:{
                std::string_view path;

                if(!argString(0, path)) return Status::Error;

                const int found = resolve(path);

                if(found >= 0) result = object(found);
                else if(m == GetNode){
                    error = "Node not found: \"" + std::string(path) + "\" (relative to \"" + node.d.name + "\").";
                    return Status::Error;
                }

                return Status::Ok;
            }
            case GetParent: if(node.parent >= 0) result = object(node.parent); return Status::Ok;
            case GetChildren:
                result = Value::newArray();

                for(int child : node.children) if(!nodes[child].freed) result.arrayPush(object(child));

                return Status::Ok;
            case GetChildCount:{
                jetscript::Int total = 0;

                for(int child : node.children) total += nodes[child].freed ? 0 : 1;

                result = Value(total);
                return Status::Ok;
            }
            case GetChild:{
                if(count < 1 || args[0].type() != Type::Int){ error = "Invalid argument for 'get_child': expected int."; return Status::Error; }
                std::vector<int> live;

                for(int child : node.children) if(!nodes[child].freed) live.push_back(child);

                jetscript::Int i = args[0].asInt();

                if(i < 0) i += jetscript::Int(live.size());

                if(i < 0 || i >= jetscript::Int(live.size())){ error = "Index p_index = " + std::to_string(args[0].asInt()) + " is out of bounds."; return Status::Error; }
                result = object(live[size_t(i)]);
                return Status::Ok;
            }
            case FindChild:{
                std::string_view name;

                if(!argString(0, name)) return Status::Error;

                std::vector<int> stack(node.children.rbegin(), node.children.rend());

                while(!stack.empty()){
                    const int i = stack.back();
                    stack.pop_back();

                    if(nodes[i].freed) continue;

                    if(nodes[i].d.name == name){ result = object(i); break; }
                    stack.insert(stack.end(), nodes[i].children.rbegin(), nodes[i].children.rend());
                }

                return Status::Ok;
            }
            case QueueFree: node.freeRequested = true; runtime_->pendingFree_ = true; return Status::Ok;
            case Play:{
                std::string_view name;

                if(count >= 1 && !argString(0, name)) return Status::Error;

                if(node.d.type == NodeType::AnimationPlayer){
                    //Godot's play(name, custom_blend, custom_speed, from_end); a negative blend uses the default
                    float blend = -1, speed = 1;

                    if(count >= 2 && !number(1, blend)) return Status::Error;

                    if(count >= 3 && !number(2, speed)) return Status::Error;

                    //as speed_scale: a huge speed would run the time to infinity
                    speed = std::clamp(speed, -100.0f, 100.0f);

                    if(!runtime_->playPlayer(node, name, speed, count >= 4 && args[3].truthy(), std::min(blend, 60.0f))){
                        error = name.empty() ? "AnimationPlayer has no animation to play." : "Animation not found: '" + std::string(name) + "'.";
                        return Status::Error;
                    }

                    return Status::Ok;
                }

                if(!runtime_->playAnimation(node, name)){
                    error = name.empty() ? "AnimatedSprite2D has no animations: set them in the Inspector." :
                                           "There is no animation with name '" + std::string(name) + "'.";
                    return Status::Error;
                }

                return Status::Ok;
            }
            case Stop:
                if(node.d.type == NodeType::AnimationPlayer){
                    runtime_->stopPlayer(node, count >= 1 && args[0].truthy());
                    return Status::Ok;
                }

                node.d.extras().playing = false;

                if(node.d.type == NodeType::Timer){
                    node.cycle = 0;
                    //as Godot's stop()
                    node.d.extras().autoplay = false;
                }

                return Status::Ok;
            case Start:{
                float wait_time = -1;

                if(count >= 1){
                    if(!args[0].isNumber() || !std::isfinite(args[0].asReal()) || args[0].asReal() > 100000){
                        error = "Invalid argument for 'start': expected the time in seconds."; return Status::Error;
                    }

                    wait_time = args[0].asReal();
                }

                runtime_->startTimer(node, wait_time);
                return Status::Ok;
            }
            case IsStopped: result = Value(!node.d.more().playing); return Status::Ok;
            case IsPlaying: result = Value(node.d.more().playing); return Status::Ok;
            case Pause: node.d.extras().playing = false; return Status::Ok;
            case PlayBackwards: case Seek: case HasAnimation: case GetAnimationList:{
                const auto& animations = node.d.more().playerAnimations;
                std::string_view name;

                if(m == GetAnimationList){
                    result = Value::newArray();

                    for(const auto& a : animations) result.arrayPush(Value(a.name));

                    return Status::Ok;
                }

                if(m == Seek){
                    float time = 0;

                    if(!number(0, time)) return Status::Error;

                    runtime_->seekPlayer(node, time, count >= 2 && args[1].truthy());
                    return Status::Ok;
                }

                if((count >= 1 || m == HasAnimation) && !argString(0, name)) return Status::Error;

                if(m == HasAnimation){
                    result = Value(std::any_of(animations.begin(), animations.end(), [&](const jetstudio::Animation& a){ return a.name == name; }));
                    return Status::Ok;
                }

                float blend = -1;

                if(count >= 2 && !number(1, blend)) return Status::Error;

                if(!runtime_->playPlayer(node, name, -1, true, std::min(blend, 60.0f))){
                    error = name.empty() ? "AnimationPlayer has no animation to play." : "Animation not found: '" + std::string(name) + "'.";
                    return Status::Error;
                }

                return Status::Ok;
            }
            case Rotate:
                if(count < 1 || !args[0].isNumber() || !std::isfinite(args[0].asReal())){
                    error = "Invalid argument for 'rotate': expected float (radians).";
                    return Status::Error;
                }

                node.d.rotation.z += args[0].asReal() * 180.0f / Pi;
                return Status::Ok;
            case AddChild:
            case RemoveChild:{
                const int child = count >= 1 && args[0].type() == Type::Object ? runtime_->indexOf(args[0].asObject()) : -1;

                if(child < 0 || nodes[child].freed){
                    error = std::string("Invalid argument for '") + methodNames[m] + "': expected a node.";
                    return Status::Error;
                }

                //add_child() runs _ready(), which may add nodes and move nodes_: nothing of node is used after it.
                const bool ok = m == AddChild ? runtime_->add_child(index, child, error) : runtime_->remove_child(index, child, error);
                return ok ? Status::Ok : Status::Error;
            }
            case Translate:{
                if(count < 1 || args[0].type() != Type::Vector3){ error = "Invalid argument for 'translate': expected Vector3."; return Status::Error; }
                const Basis local = localTransform({}, node.d.rotation, node.d.scale).basis;
                const Vec3 moved = node.d.position + local.xform(toVec(args[0].asVector3()));

                if(!moved.finite()){ error = "Resulting position is not finite."; return Status::Error; }
                node.d.position = moved;
                return Status::Ok;
            }
            case RotateX: return rotate({1, 0, 0}) ? Status::Ok : Status::Error;
            case RotateY: return rotate({0, 1, 0}) ? Status::Ok : Status::Error;
            case RotateZ: return rotate({0, 0, 1}) ? Status::Ok : Status::Error;
            case LookAt:{
                if(count < 1 || args[0].type() != Type::Vector3 || (count > 1 && args[1].type() != Type::Vector3)){
                    error = "Invalid arguments for 'look_at': expected Vector3 target and optional Vector3 up."; return Status::Error;
                }

                const Vec3 up = count > 1 ? toVec(args[1].asVector3()) : Vec3{0, 1, 0};
                const Transform global = globalOf(nodes, index);
                //-Z faces the target
                const Vec3 z = (global.origin - toVec(args[0].asVector3())).normalized();
                const Vec3 x = up.cross(z).normalized();

                if(z.length() == 0 || x.length() == 0){
                    error = "The target position and the node position are the same, or the up vector is aligned with the direction.";
                    return Status::Error;
                }

                Basis look;
                look.set_column(0, x); look.set_column(1, z.cross(x)); look.set_column(2, z);
                const Basis parent = parentGlobalOf(nodes, index).basis.orthonormalized();
                const Vec3 e = (parent.transposed() * look).euler();
                node.d.rotation = {degrees(e.x), degrees(e.y), degrees(e.z)};
                return Status::Ok;
            }
            case Show: node.d.visible = true; return Status::Ok;
            case Hide: node.d.visible = false; return Status::Ok;
            case IsVisibleInTree:{
                bool visible = true;

                for(int i = index; i >= 0 && isNode3d(nodes[i].d.type); i = nodes[i].parent) visible = visible && nodes[i].d.visible;

                result = Value(visible);
                return Status::Ok;
            }
            case UnprojectPosition: case IsPositionBehind:{
                if(count < 1 || args[0].type() != Type::Vector3){
                    error = std::string("Invalid argument for '") + methodNames[m] + "': expected Vector3.";
                    return Status::Error;
                }

                //this camera's view, as the game draws it: vertical FOV, display pixels
                const Transform global = globalOf(nodes, index);
                const Vec3 v = global.basis.orthonormalized().transposed().xform(toVec(args[0].asVector3()) - global.origin);

                if(m == IsPositionBehind){
                    result = Value(-v.z < node.d.more().near);
                    return Status::Ok;
                }

                const float focal = runtime_->height() * 0.5f / std::tan(radians(node.d.more().fov) * 0.5f);
                const float depth = std::abs(v.z) > 1e-6f ? -v.z : 1e-6f;
                result = Value(jetscript::Vector2{runtime_->width() * 0.5f + v.x / depth * focal, runtime_->height() * 0.5f - v.y / depth * focal});
                return Status::Ok;
            }
            case MakeCurrent:
                for(auto& n : nodes) if(n.d.type == node.d.type) n.d.extras().current = false;

                node.d.extras().current = true;
                return Status::Ok;
            case MoveAndSlide: result = Value(runtime_->move_and_slide(index)); return Status::Ok;
            case IsOnFloor: result = Value(node.motion().onFloor); return Status::Ok;
            case IsOnWall: result = Value(node.motion().onWall); return Status::Ok;
            case IsOnCeiling: result = Value(node.motion().onCeiling); return Status::Ok;
            case GetFloorNormal:{
                const Vec3 normal = node.motion().onFloor ? node.motion().floorNormal : Vec3{};
                result = isNode2d(node.d.type) ? Value(to2(normal)) : Value(fromVec(normal));
                return Status::Ok;
            }
            case ApplyCentralImpulse: case ApplyImpulse: case ApplyCentralForce:{
                //2D bodies take a Vector2.
                const bool flat = isNode2d(node.d.type);
                const Type wanted = flat ? Type::Vector2 : Type::Vector3;
                const bool typed = count >= 1 && args[0].type() == wanted;
                const Vec3 value = !typed ? Vec3{}
                    : flat ? Vec3{args[0].asVector2().x, args[0].asVector2().y, 0} : toVec(args[0].asVector3());

                if(!typed || !value.finite()){
                    error = std::string("Invalid argument for '") + methodNames[m] + "': expected " + jetscript::type_name(wanted) + ".";
                    return Status::Error;
                }

                //arcade: no torque
                const Vec3 force = m == ApplyCentralForce ? node.motion().force + value : node.motion().force;
                const Vec3 velocity = m == ApplyCentralForce ? node.motion().velocity
                    : node.motion().velocity + value * (1.0f / std::max(node.d.more().mass, 0.001f));

                if(!force.finite() || !velocity.finite()){ error = "Resulting velocity is not finite."; return Status::Error; }

                node.editMotion().force = force;
                node.editMotion().velocity = velocity;
                runtime_->wake(node);
                return Status::Ok;
            }
            case GetOverlappingBodies:
                result = Value::newArray();

                for(uint32_t body : node.motion().overlaps) result.arrayPush(Value::object(body));

                return Status::Ok;
            case HasOverlappingBodies: result = Value(!node.motion().overlaps.empty()); return Status::Ok;
            case OverlapsBody:{
                if(count < 1 || args[0].type() != Type::Object){ error = "Invalid argument for 'overlaps_body': expected a body."; return Status::Error; }
                result = Value(std::find(node.motion().overlaps.begin(), node.motion().overlaps.end(), args[0].asObject()) != node.motion().overlaps.end());
                return Status::Ok;
            }
            case GetOverlappingAreas:
                result = Value::newArray();

                for(uint32_t area : node.motion().areas) result.arrayPush(Value::object(area));

                return Status::Ok;
            case HasOverlappingAreas: result = Value(!node.motion().areas.empty()); return Status::Ok;
            case OverlapsArea:{
                if(count < 1 || args[0].type() != Type::Object){ error = "Invalid argument for 'overlaps_area': expected an area."; return Status::Error; }
                result = Value(std::find(node.motion().areas.begin(), node.motion().areas.end(), args[0].asObject()) != node.motion().areas.end());
                return Status::Ok;
            }
            case Restart: runtime_->restartParticles(node); return Status::Ok;
            case GetTree: result = Value::object(TreeId); return Status::Ok;
            case CreateTween:
                result = Value::object(runtime_->create_tween(id));

                if(result.isNil()){ error = "Too many tweens at once (at most 256)."; return Status::Error; }
                return Status::Ok;
        }

        return Status::NotFound;
    }

    // A finished or killed tween can still be queried, not extended.
    Status ScriptHost::tweenCall(ObjectId id, int m, const Value* args, int count, Value& result, std::string& error){
        Runtime& r = *runtime_;
        auto number = [&](int i, float& out, float low){
            if(i < count && args[i].isNumber() && std::isfinite(args[i].asReal()) && args[i].asReal() >= low){
                out = args[i].asReal();
                return true;
            }

            error = std::string("Invalid argument ") + std::to_string(i + 1) + " for '" + methodNames[m] + "': expected a number"
                + (low >= 0 ? " not below 0." : ".");
            return false;
        };

        auto choice = [&](int high, uint8_t& out){
            if(count >= 1 && args[0].type() == Type::Int && args[0].asInt() >= 0 && args[0].asInt() <= high){
                out = uint8_t(args[0].asInt());
                return true;
            }

            error = std::string("Invalid argument for '") + methodNames[m] + "': expected a Tween." + (m == SetTrans ? "TRANS_*" : "EASE_*") + " constant.";
            return false;
        };

        //the setters chain
        result = Value::object(id);

        if(id >= TweenerIdBase){
            Runtime::Tweener* tw = r.tweenerOf(id);

            if(!tw) return m == SetTrans || m == SetEase || m == SetDelay || m == From || m == FromCurrent || m == AsRelative
                //its tween is over: nothing left to change
                ? Status::Ok : Status::NotFound;
            const bool property = tw->kind == Runtime::Tweener::Kind::Property, method = tw->kind == Runtime::Tweener::Kind::Method;
            float delay = 0;

            switch(m){
                case SetTrans: if(!(property || method)) return Status::NotFound; return choice(11, tw->trans) ? Status::Ok : Status::Error;
                case SetEase: if(!(property || method)) return Status::NotFound; return choice(3, tw->ease) ? Status::Ok : Status::Error;
                case SetDelay:
                    if(tw->kind == Runtime::Tweener::Kind::Interval) return Status::NotFound;

                    if(!number(0, delay, 0)) return Status::Error;

                    tw->delay = delay;
                    return Status::Ok;
                case From:
                    if(!property) return Status::NotFound;

                    if(count < 1){ error = "Invalid argument for 'from': expected a value."; return Status::Error; }

                    tw->from = args[0];
                    tw->hasFrom = true;
                    return Status::Ok;
                case FromCurrent:{
                    if(!property) return Status::NotFound;

                    Value now;

                    if(getProperty(tw->target, tw->property, now, error) != Status::Ok) return Status::Error;

                    if(tw->component >= 0) now = Value(now.type() == Type::Vector2 ? (tw->component == 0 ? now.asVector2().x : now.asVector2().y)
                        : tw->component == 0 ? now.asVector3().x : tw->component == 1 ? now.asVector3().y : now.asVector3().z);
                    tw->from = now;
                    tw->hasFrom = true;
                    return Status::Ok;
                }
                case AsRelative: if(!property) return Status::NotFound; tw->relative = true; return Status::Ok;
                default: return Status::NotFound;
            }
        }

        Runtime::Tween* t = r.tweenOf(id);

        if(!t){
            switch(m){
                case IsValid: case IsRunning: result = Value(false); return Status::Ok;
                case GetTotalElapsedTime: result = Value(0.0f); return Status::Ok;
                case Kill: case Stop: case Pause: case Play: result = Value(); return Status::Ok;
                default:
                    if(m < 0 || m >= MethodCount || !has_method(id, methodNames[m])) return Status::NotFound;

                    error = "The Tween is no longer valid: it finished or was killed. Create a new one with create_tween().";
                    return Status::Error;
            }
        }

        auto appending = [&](){
            if(!t->started) return true;

            error = "Can not append to a Tween that has started. Use stop() first.";
            return false;
        };

        switch(m){
            case TweenProperty:{
                float duration = 0;

                if(!appending()) return Status::Error;

                if(count < 2 || args[0].type() != Type::Object || args[1].type() != Type::String){
                    error = "tween_property() needs an object and the property's name.";
                    return Status::Error;
                }

                //"position:x" tweens one component.
                std::string_view name = args[1].asString();
                int8_t component = -1;
                const size_t colon = name.find(':');

                if(colon != std::string_view::npos){
                    const std::string_view part = name.substr(colon + 1);
                    component = part == "x" || part == "r" ? 0 : part == "y" || part == "g" ? 1 : part == "z" || part == "b" ? 2 : -2;
                    name = name.substr(0, colon);
                }

                const ObjectId target = args[0].asObject();
                const int property = propertyId(name);
                Value now;
                std::string ignored;

                if(component == -2 || property < 0 || getProperty(target, property, now, ignored) != Status::Ok
                    || (component >= 0 && now.type() != Type::Vector2 && now.type() != Type::Vector3 && now.type() != Type::Color)
                    || (component == 2 && now.type() == Type::Vector2)){
                    error = "The tweened property \"" + std::string(args[1].asString()) + "\" does not exist in " + describe(target) + ".";
                    return Status::Error;
                }

                if(!number(3, duration, 0)) return Status::Error;

                auto& tw = r.addTweener(*t, Runtime::Tweener::Kind::Property);
                tw.target = target;
                tw.property = property;
                tw.component = component;
                tw.to = args[2];
                tw.duration = duration;
                result = Value::object(tw.id);
                return Status::Ok;
            }
            case TweenInterval:{
                float time = 0;

                if(!appending() || !number(0, time, 0)) return Status::Error;

                auto& tw = r.addTweener(*t, Runtime::Tweener::Kind::Interval);
                tw.duration = time;
                result = Value::object(tw.id);
                return Status::Ok;
            }
            case TweenCallback:
            case TweenMethod:{
                float duration = 0;

                if(!appending()) return Status::Error;

                if(count < 1 || args[0].type() != Type::Callable){
                    error = std::string("Invalid argument for '") + methodNames[m] + "': expected a Callable.";
                    return Status::Error;
                }

                if(m == TweenMethod && !number(3, duration, 0)) return Status::Error;

                auto& tw = r.addTweener(*t, m == TweenMethod ? Runtime::Tweener::Kind::Method : Runtime::Tweener::Kind::Callback);
                tw.callable = args[0];

                if(m == TweenMethod){
                    tw.from = args[1];
                    tw.to = args[2];
                    tw.duration = duration;
                }

                result = Value::object(tw.id);
                return Status::Ok;
            }
            case SetLoops:
                if(count >= 1 && (args[0].type() != Type::Int || args[0].asInt() < 0)){
                    error = "Invalid argument for 'set_loops': expected an int, 0 for endless loops.";
                    return Status::Error;
                }

                t->loops = count >= 1 ? int(std::min<jetscript::Int>(args[0].asInt(), 1000000)) : 0;
                return Status::Ok;
            case SetParallel: t->parallel = count < 1 || args[0].truthy(); return Status::Ok;
            case Parallel: t->joinNext = true; return Status::Ok;
            case Chain: t->newStep = true; return Status::Ok;
            case SetTrans: return choice(11, t->trans) ? Status::Ok : Status::Error;
            case SetEase: return choice(3, t->ease) ? Status::Ok : Status::Error;
            case SetSpeedScale: return number(0, t->speed, 0) ? Status::Ok : Status::Error;
            case BindNode:
                if(count < 1 || args[0].type() != Type::Object || r.indexOf(args[0].asObject()) < 0){
                    error = "Invalid argument for 'bind_node': expected a node.";
                    return Status::Error;
                }

                t->bound = args[0].asObject();
                return Status::Ok;
            case Kill: t->done = true; result = Value(); return Status::Ok;
            case Pause: t->running = false; result = Value(); return Status::Ok;
            case Play: t->running = true; result = Value(); return Status::Ok;
            case Stop:
                //back to the start; play() runs it again.
                t->running = t->started = false;
                t->step = t->loop = 0;
                t->stepTime = t->elapsed = 0;

                for(auto& tw : t->tweeners) tw.started = tw.finished = false;

                result = Value();
                return Status::Ok;
            case IsRunning: result = Value(t->running); return Status::Ok;
            case IsValid: result = Value(true); return Status::Ok;
            case GetTotalElapsedTime: result = Value(t->elapsed); return Status::Ok;
            default: return Status::NotFound;
        }
    }

}
