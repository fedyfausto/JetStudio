#pragma once
#include "obj_import.hpp"
#include "runtime.hpp"
#include "script_host.hpp"
#include <unordered_map>
#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/image_texture.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/packed_vector2_array.hpp>
#include <godot_cpp/variant/rect2i.hpp>

// Runtime wrapper for the Godot UI. Scenes come as the editor's JSON tree (jetscene v2), scripts as source text.
// assets.textures: {path: Image | {"image": Image, "palette": "Auto"|"Quantize"|"RGB565"}}
// assets.models: {path: {"obj": String, "mtl": String, "options": Dictionary}}
class JetBridge : public godot::RefCounted{
        GDCLASS(JetBridge, godot::RefCounted)
    public:
        JetBridge();
        godot::String load_scene(const godot::Dictionary& document, const godot::Dictionary& scripts, const godot::Dictionary& assets);
        godot::Dictionary import_model(const godot::String& obj, const godot::String& mtl, const godot::Dictionary& options) const;
        // a .glb or .gltf with the files it names ({uri: bytes}): nodes, parts, materials, embedded images and skeletons,
        // for the editor to build the scene from
        godot::Dictionary import_gltf(const godot::PackedByteArray& file, const godot::Dictionary& files, const godot::Dictionary& options) const;
        godot::Dictionary texture_info(const godot::Ref<godot::Image>& image, const godot::String& palette) const;
        void set_editor_camera(const godot::Vector3& position, const godot::Vector3& rotation, double fov);
        void use_editor_camera(bool enabled);
        void set_wireframe(bool enabled);
        void set_editor_canvas(bool enabled, double zoom, const godot::Vector2& origin);
        bool preview_animation(int player, const godot::String& name, double time);
        void update(double delta);
        godot::Ref<godot::ImageTexture> render_frame();
        godot::Array play_start();
        void play_stop();
        bool is_playing() const;
        void set_input(int mask);
        godot::Array take_log();
        int pick(int x, int y);
        godot::Variant floor_drop(int id) const;
        godot::Rect2i drawn_rect(int id) const;
        godot::PackedVector2Array shape_outline(int id) const;
        godot::Dictionary memory_estimate(bool textures_in_place) const;
        godot::Dictionary compile_script(const godot::String& source, const godot::String& path) const;
        godot::Array class_db() const;
        godot::Dictionary node_state(int id) const;
        godot::Dictionary statistics() const;
        godot::PackedByteArray export_pack() const;
        // The project's display size, used from the next load_scene().
        void set_resolution(int width, int height){ width_ = width; height_ = height; }
        // Input Map as [{name, keys}] in bit order, used from the next load_scene().
        void set_input_map(const godot::Array& actions);
        // The scene's res:// path and the other project scenes {path: document} for change_scene_to_file().
        // load_scene() flattens those as well.
        void set_scenes(const godot::String& path, const godot::Dictionary& others);
        // Autoload scripts as [{name, path}].
        void set_autoloads(const godot::Array& autoloads);
        godot::PackedByteArray frame_bytes() const;
    private:
        jetstudio::Runtime runtime_;
    public:
        // Converted textures by path, valid while the editor passes the same Image instance.
        struct CachedTexture{ uint64_t image = 0; int mode = -1; uint32_t paletteFps = 0; jetstudio::TextureAsset asset; };
        // Imported models by path, valid while the source text and options are unchanged.
        struct CachedModel{ int64_t stamp[3] = {0, 0, 0}; std::vector<jetstudio::ObjPart> parts; std::vector<jetstudio::SkeletonAsset> skeletons; };
    private:
        std::unordered_map<std::string, CachedTexture> textureCache_;
        std::unordered_map<std::string, CachedModel> modelCache_;
        jetstudio::ScriptHost compileHost_;
        godot::PackedByteArray rgb_;
        godot::Ref<godot::ImageTexture> texture_;
        double renderMs_ = 0, scriptMs_ = 0;
        int width_ = jetstudio::DefaultWidth, height_ = jetstudio::DefaultHeight;
        std::vector<jetstudio::InputAction> actions_ = jetstudio::defaultActions();
        godot::String scenePath_;
        godot::Dictionary otherScenes_;
        godot::Array autoloads_;
    protected:
        static void _bind_methods();
};
