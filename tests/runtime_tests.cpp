#include "gltf_import.hpp"
#include "obj_import.hpp"
#include "runtime.hpp"
#include "script_host.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>

namespace{
    int failures = 0;
    void check(bool condition, const char* message){
        if(!condition){ std::cerr << "FAIL: " << message << '\n'; ++failures; }
    }

    using namespace jetstudio;
    constexpr int Width = DefaultWidth, Height = DefaultHeight;

    NodeDesc node(uint32_t id, int32_t parent, NodeType type, const char* name){
        NodeDesc n;
        n.id = id; n.parent = parent; n.type = type; n.name = name;
        return n;
    }
    // Root, light, camera and an orange cube at the origin.
    Description scene(){
        Description d;
        d.nodes.push_back(node(1, -1, NodeType::Node3D, "World"));
        auto sun = node(2, 0, NodeType::DirectionalLight3D, "Sun");
        sun.rotation = {-50, -35, 0};
        d.nodes.push_back(sun);
        auto camera = node(3, 0, NodeType::Camera3D, "Camera3D");
        camera.position = {0, 2, 5}; camera.rotation = {-20, 0, 0}; camera.extras().current = true;
        d.nodes.push_back(camera);
        auto cube = node(4, 0, NodeType::MeshInstance3D, "Cube");
        cube.position = {0, 0.5f, 0}; cube.color = 0xf0a45b;
        d.nodes.push_back(cube);
        return d;
    }
    std::vector<uint16_t> frame(Runtime& runtime){ runtime.render(); return runtime.pixels(); }
    size_t lit(const std::vector<uint16_t>& pixels, uint32_t background = 0x161c28){
        return size_t(std::count_if(pixels.begin(), pixels.end(), [&](uint16_t c){ return c != rgb565(background); }));
    }
    bool hasLog(Runtime& runtime, const std::string& text, bool error){
        for(const auto& line : runtime.take_log()) if(line.error == error && line.text.find(text) != std::string::npos) return true;

        return false;
    }
    std::vector<uint16_t> renderScene(const Description& d){
        Runtime runtime;
        std::string error;

        if(!runtime.load(d, error)){ std::cerr << error << '\n'; return {}; }
        return frame(runtime);
    }
    std::vector<uint16_t> playScene(const Description& d, float seconds = 0, uint32_t input = 0){
        Runtime runtime;
        std::string error;
        std::vector<ScriptDiagnostic> diagnostics;

        if(!runtime.load(d, error) || !runtime.start(diagnostics)){
            std::cerr << error;

            for(const auto& e : diagnostics) std::cerr << e.path << ':' << e.line << ' ' << e.message << '\n';

            return {};
        }

        runtime.set_input(input);

        for(float t = 0; t < seconds; t += 0.05f) runtime.update(0.05f);

        runtime.update(0);
        return frame(runtime);
    }
}

// Touches most of the language: loops, match, containers, formatting, enums, typed vars, calls, $ paths, builtins.
const char* const coverageScript = R"(extends Node3D
const LIMIT := 4
enum Mode { IDLE, RUN = 5, JUMP }
@export var speed := 2.5
@export var tint := Color(1.0, 0.5, 0.25)
var counter: int = 0
var names := ["a", "b"]
var table := {"x": 1, 2: "two"}
@onready var cube = $Cube

func add(a: int, b := 3) -> int:
	return a + b

func describe(value) -> String:
	match value:
		0, 1:
			return "small"
		Mode.RUN:
			return "run"
		_:
			return "other %d" % value

func _ready():
	var total := 0
	for i in range(LIMIT):
		total += i
	for i in range(10, 0, -3):
		total += i
	for n in names:
		total += len(n)
	for k in table:
		total += 1
	for c in "xyz":
		total += 1
	var j := 0
	while j < 5:
		j += 1
		if j == 2:
			continue
		if j == 4:
			break
		total += j
	var v := Vector3(1, 2, 3) * 2.0
	v.x += 0.5
	var text := "%s %d %.2f" % ["t", total, v.length()]
	var mixed = [1, 2.5, "s", v, tint]
	mixed.append(add(1) + add(1, 1))
	table["y"] = describe(5) + describe(9)
	cube.position.y = 0.25 * speed
	print(text, " ", mixed.size(), " ", table["y"], " ", Mode.JUMP, " ", str(total is int), " ", sqrt(16.0))
)";

std::vector<std::string> runLog(Runtime& runtime){
    std::vector<std::string> lines;

    for(const auto& line : runtime.take_log()) lines.push_back((line.error ? "E " : "") + line.text);

    return lines;
}

uint32_t crc32(const uint8_t* data, size_t size){
    uint32_t crc = 0xFFFFFFFFu;

    for(size_t i = 0; i < size; ++i){
        crc ^= data[i];

        for(int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }

    return ~crc;
}

void bytecodeTests(){
    ScriptHost host;
    const char* const sources[] = {
        coverageScript,
        "extends Node3D\n@export var speed := 90.0\nfunc _process(delta):\n\trotation_degrees.y += speed * delta\n",
        "extends Node\nvar data := {}\nfunc _ready():\n\tfor i in 3:\n\t\tdata[i] = [i, str(i)]\n\tprint(data)\n",
        //Vector2 constants and exports, and a PackedScene from preload().
        "extends Sprite2D\n@export var velocity := Vector2(260, 0)\nconst HOME := Vector2(16, 8) * 2\n"
        "var bullet = preload(\"res://b.jetscene\")\nfunc _process(delta):\n\tposition += velocity * delta + HOME * 0.0\n",
    };

    for(const char* source : sources){
        auto compiled = jetscript::compile(source, "res://t.jet", host);
        check(compiled.errors.empty(), "coverage script compiles");

        if(!compiled.script){ for(auto& e : compiled.errors) std::cerr << e.line << ": " << e.message << '\n'; continue; }
        const auto bytes = jetscript::saveBytecode(*compiled.script);
        auto loaded = jetscript::loadBytecode(bytes.data(), bytes.size(), host);
        check(loaded.script != nullptr, "bytecode loads");

        if(!loaded.script){ for(auto& e : loaded.errors) std::cerr << e.message << '\n'; continue; }
        check(jetscript::saveBytecode(*loaded.script) == bytes, "bytecode round trip is stable");
        check(loaded.script->exports().size() == compiled.script->exports().size()
              && loaded.script->baseClass() == compiled.script->baseClass(), "bytecode keeps metadata");
        //every truncation and every single-byte corruption is rejected without crashing.
        for(size_t n = 0; n < bytes.size(); n += 7)
            check(jetscript::loadBytecode(bytes.data(), n, host).script == nullptr, "reject truncated bytecode");

        for(size_t i = 0; i < bytes.size(); i += 3){
            auto bad = bytes;
            bad[i] ^= 0x5a;
            check(jetscript::loadBytecode(bad.data(), bad.size(), host).script == nullptr, "reject corrupted bytecode");
        }
    }

    //corruption with a valid checksum must be caught by the verifier (or be harmless).
    auto compiled = jetscript::compile(coverageScript, "res://t.jet", host);

    if(compiled.script){
        const auto bytes = jetscript::saveBytecode(*compiled.script);
        int rejected = 0;

        for(size_t i = 20; i < bytes.size(); ++i){
            auto bad = bytes;
            bad[i] = uint8_t(bad[i] + 0x40);
            const uint32_t crc = crc32(bad.data() + 20, bad.size() - 20);

            for(int k = 0; k < 4; ++k) bad[16 + k] = uint8_t(crc >> (8 * k));

            rejected += jetscript::loadBytecode(bad.data(), bad.size(), host).script == nullptr;
        }

        check(rejected > int(bytes.size()) / 4, "verifier rejects most re-checksummed corruptions");
    }
}

// RGBA checkerboard: `colors` distinct values, optional transparent pixels.
std::vector<uint8_t> checker(int w, int h, int colors, bool holes){
    std::vector<uint8_t> rgba(size_t(w) * h * 4);

    for(int y = 0; y < h; ++y)
        for(int x = 0; x < w; ++x){
            uint8_t* p = &rgba[(size_t(y) * w + x) * 4];
            const int c = (x / 4 + y / 4) % 2;

            if(colors == 2){ p[0] = c ? 240 : 20; p[1] = c ? 200 : 40; p[2] = c ? 40 : 200; }
            //every pixel different
            else { p[0] = uint8_t(x * 2); p[1] = uint8_t(y * 2); p[2] = uint8_t((x + y) & 255); }
            p[3] = holes && (x + y) % 9 == 0 ? 0 : 255;
        }

    return rgba;
}

void materialTests(){
    std::string error;
    //conversion: palette when <= 256 colours, RGB565 otherwise, colour key for alpha.
    TextureAsset small, large, holes;
    auto a = checker(16, 16, 2, false), b = checker(128, 128, 300, false), c = checker(16, 16, 2, true);
    check(makeTexture("res://a.png", 16, 16, a.data(), small, error) && small.palette.size() == 2 && small.indices.size() == 256,
          "two-colour image becomes a 2-entry palette texture");
    check(makeTexture("res://b.png", 128, 128, b.data(), large, error) && large.palette.empty() && large.pixels.size() == 128 * 128,
          "image with more than 256 colours stays RGB565");
    check(makeTexture("res://c.png", 16, 16, c.data(), holes, error) && holes.has_alpha
          && std::find(holes.palette.begin(), holes.palette.end(), holes.alphaColor) != holes.palette.end(), "transparent pixels use a colour key");
    TextureAsset bad;
    check(!makeTexture("res://x.png", 2048, 4, b.data(), bad, error), "reject oversized textures");

    //back-face culling must not drop visible faces of closed primitives.
    //covered pixels must match; colours may differ where back faces tied in depth.
    for(int shape : {0, 1, 3, 4, 5}){
        Description d = scene();
        d.nodes[3].shape = Shape(shape);
        d.nodes[3].rotation = {20, 35, 0};
        Description open = d, front = d;
        open.nodes[3].cull = CullMode::Disabled;
        front.nodes[3].cull = CullMode::Front;
        const long all = long(lit(renderScene(open))), inside = long(lit(renderScene(front)));
        check(renderScene(d) == renderScene(open), "back-face culling keeps closed primitives intact");
        check(std::abs(inside - all) <= all / 50 + 2 && renderScene(front) != renderScene(open), "front-face culling shows the inside faces");
    }

    //textures, filtering, perspective and albedo tint change the image.
    Description plain = scene();
    plain.nodes[3].position = {0, 0.4f, 3.6f};
    plain.nodes[3].rotation = {0, 55, 0};
    plain.nodes[3].scale = {1.5f, 1.5f, 1.5f};
    plain.nodes[3].color = 0xffffff;
    Description textured = plain;
    textured.textures.push_back(small);
    textured.nodes[3].texture = 0;
    const auto untexturedFrame = renderScene(plain), texturedFrame = renderScene(textured);
    check(texturedFrame != untexturedFrame, "textured box differs from a plain box");
    Description linear = textured;
    linear.nodes[3].bilinear = true;
    Description affine = textured;
    affine.nodes[3].perspective = false;
    Description tiled = textured;
    tiled.nodes[3].uv_scale[0] = tiled.nodes[3].uv_scale[1] = 3;
    Description tinted = textured;
    tinted.nodes[3].color = 0xff0000;
    check(renderScene(linear) != texturedFrame, "bilinear filtering changes the magnified texture");
    check(renderScene(affine) != texturedFrame, "affine mapping differs from perspective-correct mapping");
    check(renderScene(tiled) != texturedFrame, "UV scale repeats the texture");
    {
        Description clamped = tiled;
        clamped.nodes[3].repeat = false;
        Description zero = clamped;
        zero.nodes[3].black_border = true;
        const auto edges = renderScene(clamped), black = renderScene(zero);
        check(std::count(black.begin(), black.end(), 0) > std::count(edges.begin(), edges.end(), 0) + 100,
              "Outside UV Black leaves the outside of the texture black");
    }
    const auto red = renderScene(tinted);
    size_t blue = 0;

    for(uint16_t px : red) blue += px & 31;

    size_t bluePlain = 0;

    for(uint16_t px : texturedFrame) bluePlain += px & 31;

    check(blue < bluePlain, "albedo colour multiplies the texture");
    Description glow = plain;
    glow.nodes[3].shading = Shading::Additive;
    glow.nodes[3].alpha = 0.6f;
    check(renderScene(glow) != untexturedFrame, "additive translucent material renders differently");

    //sky: gradient follows the camera pitch, panorama fills the background.
    Description sky = scene();
    sky.nodes.push_back(node(5, 0, NodeType::WorldEnvironment, "Env"));
    sky.nodes[4].extras().background_mode = Background::Gradient;
    sky.nodes[4].extras().skyTop = 0x0000ff; sky.nodes[4].extras().skyHorizon = 0xffffff; sky.nodes[4].extras().groundHorizon = 0x404040; sky.nodes[4].extras().groundBottom = 0x000000;
    Runtime r;
    check(r.load(sky, error), "scene with gradient sky loads");
    r.set_editor_camera({0, 1, 6}, {0, 0, 0}, 70);
    const auto level = frame(r);
    check(level[0] != level[size_t(Height - 1) * Width], "gradient: sky at the top differs from ground at the bottom");
    r.set_editor_camera({0, 1, 6}, {0.6f, 0, 0}, 70);
    check(frame(r) != level, "gradient horizon moves with the camera pitch");
    Description pano = sky;
    pano.nodes[4].extras().background_mode = Background::Panorama;
    pano.textures.push_back(large);
    pano.nodes[4].extras().sky_texture = 0;
    check(r.load(pano, error), "scene with panorama sky loads");
    r.set_editor_camera({0, 1, 6}, {0, 0, 0}, 70);
    const auto first = frame(r);
    check(std::find(large.pixels.begin(), large.pixels.end(), first[0]) != large.pixels.end(), "panorama pixels come from the texture");
    check(lit(first, 0) > 0 && r.pick(Width / 2, Height / 2 + 20) == 4, "objects render over the panorama (depth cleared)");
    r.set_editor_camera({0, 1, 6}, {0, 0.8f, 0}, 70);
    check(frame(r) != first, "panorama turns with the camera");

    //script access to material properties.
    Description scripted = textured;
    scripted.scripts.push_back({"res://uv.jet", "extends MeshInstance3D\nfunc _process(delta):\n\tuv_offset.x += 0.25\n\talpha = 0.5\n", {}});
    scripted.nodes[3].script = 0;
    check(playScene(scripted, 0.1f) != playScene(textured, 0.1f), "scripts can scroll UVs and change alpha");

    //package v4 keeps textures and material fields.
    Description packed = textured;
    packed.textures.push_back(large);
    packed.textures.push_back(holes);
    packed.nodes[3].shading = Shading::Phong;
    packed.nodes[3].uv_offset[0] = 0.5f;
    packed.nodes[3].cull = CullMode::Front;
    packed.nodes.push_back(node(9, 0, NodeType::WorldEnvironment, "Env"));
    packed.nodes.back().extras().background_mode = Background::Panorama;
    packed.nodes.back().extras().sky_texture = 1;
    const auto bytes = encode_pack(packed, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error), "pack with textures round trips");
    check(back.textures.size() == 3 && back.textures[0].palette == small.palette && back.textures[0].indices == small.indices
          && back.textures[1].pixels == large.pixels && back.textures[2].has_alpha && back.textures[2].alphaColor == holes.alphaColor,
          "pack keeps palette, RGB565 and colour-key textures");
    check(back.nodes[3].shading == Shading::Phong && back.nodes[3].uv_offset[0] == 0.5f && back.nodes[3].cull == CullMode::Front
          && back.nodes.back().more().background_mode == Background::Panorama && back.nodes.back().more().sky_texture == 1, "pack keeps material and sky fields");
    check(renderScene(packed) == renderScene(back), "decoded pack renders identically");
    Description in_place;
    check(decode_pack(bytes.data(), bytes.size(), in_place, error, true) && in_place.textures[0].packedIndices
          && in_place.textures[0].indices.empty() && renderScene(in_place) == renderScene(back)
          && encode_pack(in_place, error) == bytes, "palette textures read in place from the package render and save identically");
}

// Unit cube OBJ: two objects and materials, quads, shared per-face normals, negative indices, plus an MTL.
const char* const cubeObj = R"(# test cube
mtllib cube.mtl
v -0.5 -0.5 0.5
v 0.5 -0.5 0.5
v 0.5 0.5 0.5
v -0.5 0.5 0.5
v -0.5 -0.5 -0.5
v 0.5 -0.5 -0.5
v 0.5 0.5 -0.5
v -0.5 0.5 -0.5
vt 0 0
vt 1 0
vt 1 1
vt 0 1
vn 0 0 1
vn 0 0 -1
vn 1 0 0
vn -1 0 0
vn 0 1 0
vn 0 -1 0
o Sides
usemtl Paint
f 1/1/1 2/2/1 3/3/1 4/4/1
f 6/1/2 5/2/2 8/3/2 7/4/2
f 2/1/3 6/2/3 7/3/3 3/4/3
f 5/1/4 1/2/4 4/3/4 8/4/4
o Caps
usemtl Glass
f 4/1/5 3/2/5 7/3/5 8/4/5
f -7/1/6 -8/2/6 -4/3/6 -3/4/6
)";
const char* const cubeMtl = R"(newmtl Paint
Kd 1.0 0.5 0.0
Ns 32
newmtl Glass
Kd 0 0 1
d 0.5
map_Kd -s 1 1 1 glass.png
)";

void modelTests(){
    std::string error;
    //quantization: a many-colour image becomes a 256-entry palette close to the source.
    auto many = checker(128, 128, 300, false), holes = checker(64, 64, 300, true);
    TextureAsset quantized, direct, keyed;
    check(makeTexture("res://q.png", 128, 128, many.data(), quantized, error, PaletteMode::Quantize) && quantized.palette.size() <= 256
          && quantized.palette.size() > 200 && quantized.indices.size() == 128 * 128, "Quantize reduces to a 256-colour palette");
    long worst = 0;

    for(size_t i = 0; i < quantized.indices.size(); ++i){
        const uint16_t c = quantized.palette[quantized.indices[i]];
        const long r = long((c >> 11) << 3), g = long(((c >> 5) & 63) << 2), b = long((c & 31) << 3);
        worst = std::max({worst, std::abs(r - many[i * 4]), std::abs(g - many[i * 4 + 1]), std::abs(b - many[i * 4 + 2])});
    }

    check(worst < 48, "quantized colours stay close to the source");
    auto two = checker(16, 16, 2, false);
    check(makeTexture("res://d.png", 16, 16, two.data(), direct, error, PaletteMode::Rgb565) && direct.palette.empty()
          && direct.pixels.size() == 256, "RGB565 mode never builds a palette");
    check(makeTexture("res://k.png", 64, 64, holes.data(), keyed, error, PaletteMode::Quantize) && keyed.has_alpha
          && keyed.palette.size() <= 256, "Quantize keeps the colour key");
    bool keyOnlyOnHoles = true;

    for(size_t i = 0; i < keyed.indices.size(); ++i)
        if((keyed.palette[keyed.indices[i]] == keyed.alphaColor) != (holes[i * 4 + 3] < 128)) keyOnlyOnHoles = false;

    check(keyOnlyOnHoles, "quantized opaque pixels never take the key colour");

    //OBJ import: parts per object and material, triangulation, MTL fields, UV flip.
    std::vector<ObjPart> parts;
    std::vector<ObjMaterial> materials;
    check(importObj(cubeObj, cubeMtl, {}, parts, materials, error), "OBJ cube imports");
    check(parts.size() == 2 && parts[0].name == "Sides" && parts[0].material == "Paint" && parts[1].name == "Caps",
          "one part per object/material");
    check(parts.size() == 2 && parts[0].mesh.indices.size() == 24 && parts[1].mesh.indices.size() == 12, "quads become two triangles");
    check(parts.size() == 2 && parts[0].mesh.vertices.size() == 16 && parts[1].mesh.vertices.size() == 8, "vertices shared per face");
    check(materials.size() == 2 && materials[0].color == 0xff8000 && materials[0].shininess == 32 && materials[1].alpha == 0.5f
          && materials[1].texture == "glass.png", "MTL colour, shininess, alpha and map_Kd options");
    check(!parts.empty() && parts[0].mesh.vertices[0].v == 1.0f && parts[0].mesh.vertices[2].v == 0.0f, "OBJ V is flipped to rows");
    std::vector<ObjPart> mirrored;
    ObjImportOptions options;
    options.mirror_x = true;
    options.scale = 2;
    check(importObj(cubeObj, cubeMtl, options, mirrored, materials, error) && mirrored[0].mesh.vertices[0].position.x == 1.0f
          && mirrored[0].mesh.vertices[0].normal.z == 1.0f, "mirror X and scale");
    check(!importObj("v 0 0 0\nf 1 2 3\n", "", {}, parts, materials, error) && error.find("line 2") != std::string::npos,
          "bad face index reports the line");
    check(!importObj("v 0 0 0\n", "", {}, parts, materials, error), "OBJ without faces is rejected");
    check(importObj(cubeObj, cubeMtl, {}, parts, materials, error), "re-import");

    //imported meshes render like the primitive they model and cull correctly.
    Description box = scene();
    box.nodes[3].shading = Shading::Unlit;
    box.nodes[3].rotation = {20, 35, 0};
    Description model = box;
    model.meshes = {parts[0].mesh, parts[1].mesh};
    model.nodes[3].shape = Shape::Mesh;
    model.nodes[3].mesh = 0;
    auto caps = model.nodes[3];
    caps.id = 5; caps.name = "Caps"; caps.mesh = 1;
    model.nodes.push_back(caps);
    const auto primitive = renderScene(box), imported = renderScene(model);
    check(!imported.empty() && std::labs(long(lit(imported)) - long(lit(primitive))) <= long(lit(primitive)) / 50,
          "imported cube covers the same pixels as the Box primitive");
    Description open = model;
    open.nodes[3].cull = open.nodes[4].cull = CullMode::Disabled;
    check(renderScene(open) == imported, "imported winding faces outwards (culling keeps it intact)");
    options = {};
    options.flip_faces = true;
    std::vector<ObjPart> inside;
    check(importObj(cubeObj, cubeMtl, options, inside, materials, error), "flip faces imports");
    //lit shading shows the inverted normals (unlit, both silhouettes are equal).
    Description litModel = model, flipped = model;
    litModel.nodes[3].shading = litModel.nodes[4].shading = Shading::Gouraud;
    flipped.nodes[3].shading = flipped.nodes[4].shading = Shading::Gouraud;
    flipped.meshes = {inside[0].mesh, inside[1].mesh};
    check(renderScene(flipped) != renderScene(litModel), "flip faces turns the model inside out");
    Description empty = model;
    empty.nodes[3].mesh = empty.nodes[4].mesh = -1;
    Runtime runtime;
    check(runtime.load(empty, error), "MeshInstance3D without a model loads");
    frame(runtime);
    check(runtime.triangles() == 0, "a mesh without a model draws nothing");
    empty.nodes[3].mesh = 7;
    check(!runtime.load(empty, error), "reject a mesh index out of range");

    //quad and Torus primitives.
    Description torus = scene();
    torus.nodes[3].shape = Shape::Torus;
    torus.nodes[3].rotation = {50, 20, 0};
    Description torusOpen = torus;
    torusOpen.nodes[3].cull = CullMode::Disabled;
    check(lit(renderScene(torus)) > 500 && renderScene(torus) == renderScene(torusOpen), "torus renders closed and outward");
    Description quad = scene();
    quad.nodes[3].shape = Shape::Quad;
    quad.nodes[3].shading = Shading::Unlit;
    const size_t quadFront = lit(renderScene(quad));
    quad.nodes[3].rotation = {0, 180, 0};
    const size_t quadBack = lit(renderScene(quad));
    check(quadFront > 100 && quadBack == 0, "quad faces +Z and its back is culled");
    quad.nodes[3].cull = CullMode::Disabled;
    check(lit(renderScene(quad)) == quadFront, "quad without culling is two-sided");

    //diffuse coefficient darkens lit materials; environment reflection moves with the camera.
    Description shiny = scene();
    shiny.nodes[3].shading = Shading::Phong;
    shiny.nodes[3].color = 0xffffff;
    Description dull = shiny;
    dull.nodes[3].diffuse = 0.3f;
    auto brightness = [](const std::vector<uint16_t>& px){
        size_t sum = 0;

        for(uint16_t c : px) sum += (c >> 11) + ((c >> 5) & 63) / 2 + (c & 31);

        return sum;
    };

    check(brightness(renderScene(dull)) < brightness(renderScene(shiny)), "lower diffuse is darker");
    Description mirror = scene();
    TextureAsset environment;
    check(makeTexture("res://env.png", 128, 128, many.data(), environment, error), "environment texture");
    mirror.textures.push_back(environment);
    mirror.nodes[3].texture = 0;
    mirror.nodes[3].color = 0xffffff;
    mirror.nodes[3].shading = Shading::Unlit;
    Description chrome = mirror;
    chrome.nodes[3].reflection = true;
    check(renderScene(chrome) != renderScene(mirror), "reflection replaces the authored UVs");
    Runtime reflective;
    check(reflective.load(chrome, error), "reflective scene loads");
    reflective.set_editor_camera({0.3f, 1.6f, 4}, {-15, 4, 0}, 70);
    const auto viewA = frame(reflective);
    reflective.set_editor_camera({-0.3f, 1.6f, 4}, {-15, -4, 0}, 70);
    const auto viewB = frame(reflective);
    Runtime fixed;
    check(fixed.load(mirror, error), "plain textured scene loads");
    fixed.set_editor_camera({0.3f, 1.6f, 4}, {-15, 4, 0}, 70);
    const auto plainA = frame(fixed);
    check(viewA != plainA && viewB != viewA, "reflection follows the camera");

    //2D nodes over the 3D scene: fill, alpha, nesting, text, texture, picking.
    Description hud = scene();
    auto panel = node(10, 0, NodeType::ColorRect, "Panel");
    panel.position = {10, 10, 0}; panel.extras().size = {40, 30, 0}; panel.color = 0xff0000; panel.alpha = 1;
    hud.nodes.push_back(panel);
    auto inner = node(11, 4, NodeType::ColorRect, "Inner");
    inner.position = {5, 5, 0}; inner.extras().size = {4, 4, 0}; inner.color = 0x00ff00; inner.alpha = 1;
    hud.nodes.push_back(inner);
    auto title = node(12, 0, NodeType::Label, "Title");
    title.position = {100, 200, 0}; title.extras().text = "HI"; title.extras().text_scale = 2; title.color = 0xffffff; title.alpha = 1;
    hud.nodes.push_back(title);
    auto icon = node(13, 0, NodeType::TextureRect, "Icon");
    icon.position = {250, 20, 0}; icon.texture = 0; icon.extras().text_scale = 2; icon.color = 0xffffff; icon.alpha = 1; icon.extras().size = {0, 0, 0};
    hud.nodes.push_back(icon);
    TextureAsset twoColour;
    check(makeTexture("res://icon.png", 16, 16, two.data(), twoColour, error), "icon texture");
    hud.textures.push_back(twoColour);
    Runtime overlay;
    check(overlay.load(hud, error), "scene with 2D nodes loads");

    if(!error.empty()) std::cerr << error << '\n';

    auto px = frame(overlay);
    auto at = [&](int x, int y){ return px[size_t(y) * Width + size_t(x)]; };
    check(at(12, 12) == rgb565(0xff0000) && at(16, 16) == rgb565(0x00ff00), "ColorRect fills; child Control is relative to its parent");
    size_t white = 0;

    for(int y = 200; y < 230; ++y) for(int x = 100; x < 128; ++x) white += at(x, y) == rgb565(0xffffff);

    check(white > 40, "Label draws scaled bitmap text");
    check(at(250, 20) == twoColour.palette[twoColour.indices[0]] && at(281, 51) == twoColour.palette[twoColour.indices[255]],
          "TextureRect draws the texture at integer scale");
    check(overlay.pick(12, 12) == 10 && overlay.pick(16, 16) == 11 && overlay.pick(110, 205) == 12 && overlay.pick(260, 30) == 13,
          "2D nodes are picked before 3D objects");
    hud.nodes[4].alpha = 0.5f;
    hud.nodes[5].visible = false;
    check(overlay.load(hud, error), "translucent panel loads");
    px = frame(overlay);
    check(at(12, 12) != rgb565(0xff0000) && at(16, 16) != rgb565(0x00ff00), "alpha blends; hidden parent hides children");
    hud.nodes[5].visible = true;
    hud.scripts.push_back({"res://hud.jet", "extends Label\nfunc _process(delta):\n\ttext = \"SCORE 99\"\n\tposition.x = 20.0\n", {}});
    hud.nodes[6].script = 0;
    check(playScene(hud, 0.1f) != renderScene(hud), "scripts change Label text and Control position");

    //a plain Control draws nothing; its children sit relative to it and hide and fade with it.
    Description group = scene();
    auto groupRoot = node(10, 0, NodeType::Control, "HUD");
    groupRoot.position = {40, 40, 0};
    group.nodes.push_back(groupRoot);
    auto bar = node(11, 4, NodeType::ColorRect, "Bar");
    bar.position = {2, 2, 0}; bar.extras().size = {6, 6, 0}; bar.color = 0xff0000; bar.alpha = 1;
    group.nodes.push_back(bar);
    check(overlay.load(group, error), "scene with a plain Control loads");
    px = frame(overlay);
    check(at(43, 43) == rgb565(0xff0000) && at(41, 41) != rgb565(0xff0000) && overlay.pick(41, 41) != 10,
          "a Control groups its children and draws nothing");
    group.nodes[4].alpha = 0.5f;
    check(overlay.load(group, error), "faded Control loads");
    px = frame(overlay);
    const uint16_t faded = at(43, 43);
    group.nodes[4].alpha = 1;
    group.nodes[4].visible = false;
    check(overlay.load(group, error), "hidden Control loads");
    px = frame(overlay);
    check(faded != rgb565(0xff0000) && faded != at(43, 43) && at(43, 43) != rgb565(0xff0000), "children fade and hide with their Control");
    const auto groupBytes = encode_pack(group, error);
    Description groupBack;
    check(decode_pack(groupBytes.data(), groupBytes.size(), groupBack, error) && groupBack.nodes[4].type == NodeType::Control,
          "the package keeps plain Controls");

    //draw order bands: Background never hides later geometry, On Top covers it.
    auto pair = [](DrawOrder nearOrder, DrawOrder farOrder){
        Description d = scene();
        d.nodes[3].shading = Shading::Unlit;
        d.nodes[3].color = 0xff0000;
        //near the camera
        d.nodes[3].position = {0, 0.6f, 2.5f};
        d.nodes[3].draw_order = nearOrder;
        auto far = node(5, 0, NodeType::MeshInstance3D, "Far");
        far.shading = Shading::Unlit;
        far.color = 0x0000ff;
        far.position = {0, 0.6f, -1};
        far.scale = {2, 2, 2};
        far.draw_order = farOrder;
        d.nodes.push_back(far);
        Runtime r;
        std::string e;
        r.load(d, e);
        r.set_editor_camera({0, 1, 6}, {-0.08f, 0, 0}, 70);
        r.render();
        return r.pixels()[size_t(Height / 2 + 6) * Width + Width / 2];
    };

    check(pair(DrawOrder::Default, DrawOrder::Default) == rgb565(0xff0000), "nearer object hides the farther one");
    check(pair(DrawOrder::Background, DrawOrder::Default) == rgb565(0x0000ff), "Background geometry never hides later geometry");
    check(pair(DrawOrder::Default, DrawOrder::OnTop) == rgb565(0x0000ff), "On Top geometry covers nearer geometry");
    //translucent surfaces in front blend with what is behind them.
    {
        Description d = scene();
        d.nodes[3].shading = Shading::Unlit;
        d.nodes[3].color = 0xff0000;
        auto glass = node(5, 0, NodeType::MeshInstance3D, "Glass");
        glass.shape = Shape::Quad;
        glass.shading = Shading::Unlit;
        glass.color = 0x0000ff;
        glass.alpha = 0.5f;
        glass.position = {0, 0.5f, 1.5f};
        glass.scale = {3, 3, 1};
        d.nodes.push_back(glass);
        Runtime r;
        std::string e;
        r.load(d, e);
        r.set_editor_camera({0, 0.5f, 6}, {0, 0, 0}, 70);
        r.render();
        const uint16_t c = r.pixels()[size_t(Height / 2) * Width + Width / 2];
        //Jet's blend is not linear in alpha: both colours just have to be present.
        check((c >> 11) >= 4 && (c & 31) >= 4, "a translucent quad in front shows the object behind it");
    }

    //the screen resolution travels with the scene and the package.
    {
        Description wide = scene();
        wide.width = 480;
        wide.height = 320;
        Runtime r;
        check(r.load(wide, error) && r.width() == 480 && r.pixels().size() == size_t(480 * 320), "framebuffer follows the scene resolution");
        r.render();
        check(lit(r.pixels()) > 1000, "a 480x320 scene renders");
        const auto bytes = encode_pack(wide, error);
        Description back;
        check(decode_pack(bytes.data(), bytes.size(), back, error) && back.width == 480 && back.height == 320, "pack keeps the resolution");
        check(r.load(scene(), error) && r.pixels().size() == size_t(Width * Height), "loading a 320x240 scene resizes back");
    }

    //package v7: resolution, meshes, primitives, 2D nodes, draw order and the new material fields.
    Description packed = hud;
    packed.meshes = model.meshes;
    auto car = model.nodes[3];
    car.id = 20; car.parent = 0; car.name = "Car"; car.diffuse = 0.4f; car.reflection = true; car.texture = 0;
    car.draw_order = DrawOrder::Background;
    packed.nodes.push_back(car);
    auto ring = torus.nodes[3];
    ring.id = 21; ring.parent = 0; ring.name = "Ring"; ring.position = {1.5f, 0.5f, 0};
    packed.nodes.push_back(ring);
    const auto bytes = encode_pack(packed, error);

    if(bytes.empty()) std::cerr << "pack: " << error << '\n';

    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error), "pack v19 round trips");
    check(back.meshes.size() == 2 && back.meshes[0].vertices.size() == model.meshes[0].vertices.size()
          && back.meshes[0].indices == model.meshes[0].indices, "pack keeps imported meshes");
    const auto& c = back.nodes[back.nodes.size() - 2];
    check(c.shape == Shape::Mesh && c.mesh == 0 && c.diffuse == 0.4f && c.reflection && c.draw_order == DrawOrder::Background
          && back.nodes.back().shape == Shape::Torus,
          "pack keeps mesh references and material fields");
    check(back.nodes[6].type == NodeType::Label && back.nodes[6].more().text == "HI" && back.nodes[6].more().text_scale == 2
          && back.nodes[4].more().size.x == 40, "pack keeps 2D nodes");
    check(renderScene(packed) == renderScene(back), "decoded v14 pack renders identically");
}

NodeDesc shape(uint32_t id, int32_t parent, CollisionKind kind, Vec3 size = {1, 1, 1}, float radius = 0.5f, float height = 2){
    NodeDesc n = node(id, parent, NodeType::CollisionShape3D, "Shape");
    n.extras().collision = kind; n.extras().boxSize = size; n.extras().radius = radius; n.extras().height = height;
    return n;
}
// Static 20x1x20 floor with its top at y = 0.
Description floorScene(){
    Description d;
    d.nodes.push_back(node(1, -1, NodeType::Node3D, "World"));
    auto floor = node(2, 0, NodeType::StaticBody3D, "Floor");
    floor.position = {0, -0.5f, 0};
    d.nodes.push_back(floor);
    d.nodes.push_back(shape(3, 1, CollisionKind::Box, {20, 1, 20}));
    return d;
}
// Adds a body with one shape child; returns the body's node index.
int addBody(Description& d, uint32_t id, NodeType type, const char* name, Vec3 position, NodeDesc collision){
    auto body = node(id, 0, type, name);
    body.position = position;
    d.nodes.push_back(body);
    const int index = int(d.nodes.size()) - 1;
    collision.id = id + 1000;
    collision.parent = index;
    d.nodes.push_back(collision);
    return index;
}
Vec3 positionOf(Runtime& runtime, uint32_t id){
    NodeDesc out;
    runtime.node_state(id, out);
    return out.position;
}
void simulate(Runtime& runtime, float seconds){
    for(float t = 0; t < seconds; t += 1.0f / 60) runtime.update(1.0f / 60);
}
bool startScene(Runtime& runtime, const Description& d){
    std::string error;
    std::vector<ScriptDiagnostic> diagnostics;
    const bool ok = runtime.load(d, error) && runtime.start(diagnostics);

    if(!ok){
        std::cerr << error;

        for(const auto& e : diagnostics) std::cerr << e.path << ':' << e.line << ' ' << e.message << '\n';
    }

    return ok;
}

void physicsTests(){
    std::string error;
    //a ball falls, lands on the floor and goes to sleep.
    {
        Description d = floorScene();
        addBody(d, 10, NodeType::RigidBody3D, "Ball", {0, 3, 0}, shape(0, 0, CollisionKind::Sphere));
        Runtime r;
        check(startScene(r, d), "physics scene starts");
        simulate(r, 0.3f);
        check(positionOf(r, 10).y < 2.7f, "a rigid body falls");
        simulate(r, 3);
        const float y = positionOf(r, 10).y;
        check(std::abs(y - 0.5f) < 0.03f, "the ball rests on the floor");
        NodeDesc state;
        check(r.node_state(10, state), "rigid body state");
    }

    //bounce.
    {
        Description d = floorScene();
        const int ball = addBody(d, 10, NodeType::RigidBody3D, "Ball", {0, 3, 0}, shape(0, 0, CollisionKind::Sphere));
        d.nodes[size_t(ball)].extras().bounce = 0.8f;
        Runtime r;
        startScene(r, d);
        float lowest = 10, highestAfter = 0;
        bool landed = false;

        for(int i = 0; i < 180; ++i){
            r.update(1.0f / 60);
            const float y = positionOf(r, 10).y;

            if(y < 0.6f) landed = true;

            if(!landed) lowest = std::min(lowest, y);
            else highestAfter = std::max(highestAfter, y);
        }

        check(landed && highestAfter > 1.5f, "a bouncy ball bounces back up");
    }

    //a box lands on a box.
    {
        Description d = floorScene();
        addBody(d, 10, NodeType::StaticBody3D, "Crate", {0, 0.5f, 0}, shape(0, 0, CollisionKind::Box));
        addBody(d, 20, NodeType::RigidBody3D, "Top", {0.2f, 3, 0}, shape(0, 0, CollisionKind::Box));
        Runtime r;
        startScene(r, d);
        simulate(r, 3);
        check(std::abs(positionOf(r, 20).y - 1.5f) < 0.03f, "a rigid box rests on a box");
    }

    const char* walker = R"(extends CharacterBody3D
@export var walk := Vector3.ZERO
var floor_time := 0.0

func _physics_process(delta):
	velocity.y -= 9.8 * delta
	velocity.x = walk.x
	velocity.z = walk.z
	move_and_slide()
	if is_on_floor():
		floor_time += delta
	if floor_time > 0.5 and floor_time < 0.52:
		print("floor ", is_on_floor())
)";
    //character: falls, stands on the floor, stops at a wall.
    {
        Description d = floorScene();
        const int c = addBody(d, 10, NodeType::CharacterBody3D, "Player", {0, 2, 0}, shape(0, 0, CollisionKind::Capsule));
        d.scripts.push_back({"res://walker.jet", walker, {}});
        d.nodes[size_t(c)].script = 0;
        d.nodes[size_t(c)].overrides.push_back({"walk", jetscript::Value(jetscript::Vector3{4, 0, 0})});
        addBody(d, 30, NodeType::StaticBody3D, "Wall", {3, 1, 0}, shape(0, 0, CollisionKind::Box, {1, 2, 4}));
        Runtime r;
        check(startScene(r, d), "character scene starts");
        simulate(r, 2);
        const Vec3 p = positionOf(r, 10);
        check(hasLog(r, "floor true", false), "the character lands on the floor (is_on_floor)");
        check(std::abs(p.y - 1.0f) < 0.05f, "the capsule stands on the floor");
        check(p.x > 1.8f && p.x < 2.05f, "the character stops at the wall");
    }

    auto slope = [&](float degrees_){
        Description d = floorScene();
        auto ramp = node(30, 0, NodeType::StaticBody3D, "Ramp");
        ramp.position = {0, 0, 0};
        ramp.rotation = {0, 0, degrees_};
        d.nodes.push_back(ramp);
        d.nodes.push_back(shape(31, int32_t(d.nodes.size()) - 1, CollisionKind::Box, {10, 1, 4}));
        const int c = addBody(d, 10, NodeType::CharacterBody3D, "Player", {0, 2.5f, 0}, shape(0, 0, CollisionKind::Capsule));
        d.scripts.push_back({"res://walker.jet", walker, {}});
        d.nodes[size_t(c)].script = 0;
        Runtime r;
        startScene(r, d);
        simulate(r, 1);
        const float startX = positionOf(r, 10).x;
        simulate(r, 2);
        return std::abs(positionOf(r, 10).x - startX);
    };

    check(slope(20) < 0.05f, "standing on a gentle slope does not slide");
    check(slope(60) > 0.5f, "a steep slope is a wall: the character slides down");
    //a script disables the floor's shape: the ball resting on it falls.
    {
        Description d = floorScene();
        d.scripts.push_back({"res://floor.jet", "extends StaticBody3D\nvar t := 0.0\nfunc _physics_process(delta):\n"
                             "\tt += delta\n\tif t > 1.0:\n\t\tget_node(\"Shape\").disabled = true\n", {}});
        d.nodes[1].script = 0;
        addBody(d, 10, NodeType::RigidBody3D, "Ball", {0, 1, 0}, shape(0, 0, CollisionKind::Sphere));
        Runtime r;
        startScene(r, d);
        simulate(r, 0.9f);
        const float resting = positionOf(r, 10).y;
        simulate(r, 1);
        check(std::abs(resting - 0.5f) < 0.03f && positionOf(r, 10).y < -1, "disabling a shape at run time removes it");
    }

    //a character standing on a moving platform rides it.
    {
        Description d = floorScene();
        const int platform = addBody(d, 30, NodeType::StaticBody3D, "Platform", {0, 1, 0}, shape(0, 0, CollisionKind::Box, {3, 0.2f, 3}));
        d.scripts.push_back({"res://walker.jet", walker, {}});
        d.scripts.push_back({"res://mover.jet", "extends StaticBody3D\nfunc _physics_process(delta):\n\tposition.x += 1.0 * delta\n", {}});
        d.nodes[size_t(platform)].script = 1;
        const int c = addBody(d, 10, NodeType::CharacterBody3D, "Player", {0, 2.2f, 0}, shape(0, 0, CollisionKind::Capsule));
        d.nodes[size_t(c)].script = 0;
        Runtime r;
        startScene(r, d);
        simulate(r, 0.5f);
        const float offset = positionOf(r, 10).x - positionOf(r, 30).x;
        simulate(r, 1.5f);
        check(std::abs(positionOf(r, 10).x - positionOf(r, 30).x - offset) < 0.05f && positionOf(r, 30).x > 1.5f,
              "a character rides a moving platform");
    }

    //area: a falling ball enters and leaves it.
    {
        Description d = floorScene();
        addBody(d, 10, NodeType::RigidBody3D, "Ball", {0, 5, 0}, shape(0, 0, CollisionKind::Sphere));
        const int area = addBody(d, 20, NodeType::Area3D, "Zone", {0, 3, 0}, shape(0, 0, CollisionKind::Box, {2, 0.5f, 2}));
        d.scripts.push_back({"res://zone.jet", "extends Area3D\nfunc _on_body_entered(body):\n\tprint(\"in \", body.name, \" \", get_overlapping_bodies().size())\nfunc _on_body_exited(body):\n\tprint(\"out \", body.name)\n", {}});
        d.nodes[size_t(area)].script = 0;
        Runtime r;
        check(startScene(r, d), "area scene starts");
        simulate(r, 3);
        const auto log = runLog(r);
        const bool in = std::find(log.begin(), log.end(), "in Ball 1") != log.end();
        const bool out = std::find(log.begin(), log.end(), "out Ball") != log.end();
        check(in && out, "Area3D calls _on_body_entered and _on_body_exited");
    }

    //the character pushes a crate.
    {
        Description d = floorScene();
        const int c = addBody(d, 10, NodeType::CharacterBody3D, "Player", {0, 1, 0}, shape(0, 0, CollisionKind::Capsule));
        d.scripts.push_back({"res://walker.jet", walker, {}});
        d.nodes[size_t(c)].script = 0;
        d.nodes[size_t(c)].overrides.push_back({"walk", jetscript::Value(jetscript::Vector3{3, 0, 0})});
        addBody(d, 30, NodeType::RigidBody3D, "Crate", {1.5f, 0.5f, 0}, shape(0, 0, CollisionKind::Box));
        Runtime r;
        startScene(r, d);
        simulate(r, 2);
        check(positionOf(r, 30).x > 3 && positionOf(r, 10).x > 2, "the character pushes a rigid crate");
    }

    //layers and masks.
    {
        Description d = floorScene();
        const int ball = addBody(d, 10, NodeType::RigidBody3D, "Ghost", {0, 2, 0}, shape(0, 0, CollisionKind::Sphere));
        d.nodes[size_t(ball)].extras().collision_layer = 2;
        d.nodes[size_t(ball)].extras().collision_mask = 2;
        Runtime r;
        startScene(r, d);
        simulate(r, 1.5f);
        check(positionOf(r, 10).y < -1, "bodies on other layers do not collide");
    }

    //package v14 keeps the physics fields; 30 balls cost a few milliseconds per second.
    {
        Description d = floorScene();

        for(int i = 0; i < 30; ++i){
            const int ball = addBody(d, uint32_t(100 + i * 2), NodeType::RigidBody3D, "Ball", {float(i % 6) - 2.5f, 1.0f + float(i / 6) * 1.2f, 0},
                                      shape(0, 0, CollisionKind::Sphere, {1, 1, 1}, 0.4f));
            d.nodes[size_t(ball)].name = "Ball" + std::to_string(i);
        }

        d.nodes[3].extras().bounce = 0.3f;
        d.nodes[3].extras().linear_velocity = {1, 2, 3};
        const auto bytes = encode_pack(d, error);
        Description back;
        check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[3].more().bounce == 0.3f && back.nodes[4].more().radius == 0.4f
              && back.nodes[4].more().collision == CollisionKind::Sphere && back.nodes[3].more().linear_velocity.z == 3, "pack keeps the physics fields");
        Runtime r;
        startScene(r, d);
        const auto t0 = std::chrono::steady_clock::now();
        simulate(r, 1);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::cout << "timing: 30 rigid spheres, 60 physics steps " << ms << " ms\n";
        bool above = true;

        for(int i = 0; i < 30; ++i) above = above && positionOf(r, uint32_t(100 + i * 2)).y > 0.3f;

        check(above, "a pile of balls stays above the floor");
    }
}

// CPUParticles3D: Godot's emission cycle on the pool of Jet's ParticleSystem.
void particleTests(){
    std::string error;
    auto emitter = [](Description& d) -> NodeDesc& {
        auto p = node(20, 0, NodeType::CPUParticles3D, "Particles");
        p.position = {0, 1, 0};
        p.extras().direction = {0, 1, 0};
        p.extras().spread = 20;
        p.extras().velocityMin = p.extras().velocityMax = 2;
        d.nodes.push_back(p);
        return d.nodes.back();
    };

    auto step = [](Runtime& r, float seconds){
        for(float t = 0; t < seconds; t += 1.0f / 60){ r.update(1.0f / 60); r.render(); }
    };

    //continuous emission: `amount` particles over each lifetime, drawn over the scene.
    {
        Description d = scene();
        auto& p = emitter(d);
        p.extras().amount = 20;
        p.extras().lifetime = 1;
        Runtime r;
        check(startScene(r, d), "particle scene starts");
        step(r, 0.5f);
        const int half = r.liveParticles();
        step(r, 1.5f);
        const int steady = r.liveParticles();
        check(half >= 9 && half <= 11 && steady >= 19 && steady <= 20, "particles: amount per lifetime");
        const auto with = frame(r);
        const int drawn = r.triangles();
        Description off = d;
        off.nodes.back().extras().emitting = false;
        Runtime quiet;
        startScene(quiet, off);
        step(quiet, 2);
        check(quiet.liveParticles() == 0 && frame(quiet) != with && drawn > quiet.triangles(), "particles are drawn (one streak each)");
    }

    //one shot, explosiveness 1: the whole amount at once, then the emitter stops.
    {
        Description d = scene();
        auto& p = emitter(d);
        p.extras().amount = 30;
        p.extras().lifetime = 0.5f;
        p.extras().explosiveness = 1;
        p.extras().one_shot = true;
        Runtime r;
        startScene(r, d);
        step(r, 1.0f / 60);
        const int burst = r.liveParticles();
        step(r, 0.6f);
        NodeDesc state;
        r.node_state(20, state);
        check(burst == 30 && r.liveParticles() == 0 && !state.more().emitting, "one-shot explosive burst ends and stops emitting");
    }

    //pool limit and lifetime randomness; emission shapes stay inside their volume.
    {
        Description d = scene();
        auto& p = emitter(d);
        p.extras().amount = 200;
        p.extras().lifetime = 2;
        p.extras().explosiveness = 1;
        p.extras().lifetime_randomness = 1;
        p.extras().emission_shape = EmissionShape::Box;
        p.extras().emissionBox = {3, 0.1f, 3};
        Runtime r;
        startScene(r, d);
        step(r, 1.0f / 60);
        const int all = r.liveParticles();
        step(r, 1);
        //lifetimes shorter than the first frame expire at once.
        check(all >= 195 && all <= 200 && r.liveParticles() > 20 && r.liveParticles() < 180, "200-particle pool, randomized lifetimes");
    }

    //puff style (smoke): soft discs over the scene, coloured by the node; damping slows them.
    {
        Description d = scene();
        auto& p = emitter(d);
        p.extras().particle_style = ParticleStyle::Puff;
        p.extras().amount = 30;
        p.extras().lifetime = 2;
        p.color = 0xff0000;
        p.extras().color_end = 0xff0000;
        p.alpha = 1;
        p.extras().puff_size = p.extras().puff_size_end = 0.5f;
        p.extras().velocityMin = p.extras().velocityMax = 3;
        p.extras().gravity = {};
        Runtime r;
        startScene(r, d);
        step(r, 1);
        const auto smoke = frame(r);
        const size_t red = size_t(std::count_if(smoke.begin(), smoke.end(), [](uint16_t c){ return (c >> 11) > 24 && ((c >> 5) & 63) < 20; }));
        Description slow = d;
        //stops within a second: puffs stay near the emitter
        slow.nodes.back().extras().damping_min = slow.nodes.back().extras().damping_max = 3;
        Runtime damped;
        startScene(damped, slow);
        step(damped, 1);
        check(red > 200 && r.triangles() > 0 && frame(damped) != smoke, "puff particles draw coloured discs; damping changes the motion");
    }

    //a mesh in front hides the puffs behind it (z-buffer), not those beside it.
    {
        Description d = scene();
        d.nodes[3].shading = Shading::Unlit;
        d.nodes[3].color = 0x0000ff;
        d.nodes[3].position = {0, 1, 0};
        auto& p = emitter(d);
        //behind the cube, on the line from the camera (0, 2, 5)
        p.position = {0, 0.6f, -2};
        p.extras().particle_style = ParticleStyle::Puff;
        p.extras().amount = 1; p.extras().explosiveness = 1; p.extras().lifetime = 10;
        p.extras().gravity = {}; p.color = p.extras().color_end = 0x00ff00; p.alpha = 1; p.extras().puff_size = p.extras().puff_size_end = 4;
        //stays where it is emitted
        p.extras().velocityMin = p.extras().velocityMax = 0;
        auto green = [](uint16_t c){ return ((c >> 5) & 63) > 30 && (c >> 11) < 8; };
        const auto plain = renderScene(d);
        int x0 = Width, y0 = Height, x1 = -1, y1 = -1;

        //an empty frame means the scene did not load
        check(plain.size() == size_t(Width) * Height, "the occlusion scene renders");

        for(int y = 0; y < Height && plain.size() == size_t(Width) * Height; ++y)
            for(int x = 0; x < Width; ++x)
                if(plain[size_t(y) * Width + x] == rgb565(0x0000ff)){ x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
        const size_t centre = size_t((y0 + y1) / 2) * Width + size_t((x0 + x1) / 2), beside = size_t((y0 + y1) / 2) * Width + size_t(std::max(0, x0 - 8));
        Runtime r;
        startScene(r, d);
        step(r, 1.5f);
        const auto pixels = frame(r);
        check(x1 >= 0 && pixels[centre] == rgb565(0x0000ff) && green(pixels[beside]), "a mesh in front hides the puffs behind it");
        Description over = d;
        over.nodes.back().extras().no_depth_test = true;
        Runtime rOver;
        startScene(rOver, over);
        step(rOver, 1.5f);
        check(green(frame(rOver)[centre]), "No Depth Test puffs are drawn over the meshes");
        //Jet's sparks: hidden by the z-buffer, over the cube with No Depth Test.
        auto sparksOnCube = [&](bool overMeshes){
            Description s = d;
            auto& e = s.nodes.back();
            e.extras().particle_style = ParticleStyle::Sparks; e.extras().additive = false; e.extras().no_depth_test = overMeshes;
            e.extras().amount = 150; e.extras().spread = 180; e.extras().velocityMin = e.extras().velocityMax = 0.3f; e.extras().emission_shape = EmissionShape::Sphere;
            e.extras().emissionRadius = 0.3f;
            Runtime rs;
            startScene(rs, s);
            step(rs, 0.1f);
            const auto px = frame(rs);
            int white = 0;

            for(int y = y0; y <= y1; ++y)
                for(int x = x0; x <= x1; ++x) white += (px[size_t(y) * Width + x] >> 11) > 24;

            return white;
        };

        check(sparksOnCube(false) == 0 && sparksOnCube(true) > 10, "Jet's sparks: depth tested, or over the meshes with No Depth Test");
    }

    //script API: properties and restart(), as in Godot.
    {
        Description d = scene();
        auto& p = emitter(d);
        p.extras().emitting = false;
        p.script = 0;
        d.scripts.push_back({"res://burst.jet", "extends CPUParticles3D\nvar done := false\nfunc _ready():\n"
            "\tamount = 5\n\tone_shot = true\n\texplosiveness = 1.0\n\tlifetime = 0.2\n\tgravity = Vector3(0, -2, 0)\n\trestart()\n"
            "func _process(delta):\n\tif not emitting and not done:\n\t\tdone = true\n\t\tprint(\"finished \", amount, \" \", gravity.y)\n", {}});
        Runtime r;
        check(startScene(r, d), "particle script starts");
        step(r, 0.5f);
        check(hasLog(r, "finished 5 -2", false), "restart() runs one cycle; properties read back");
    }

    //package v14 keeps the particle fields; out-of-range values are rejected.
    {
        Description d = scene();
        auto& p = emitter(d);
        p.extras().amount = 64; p.extras().lifetime = 1.5f; p.extras().one_shot = true; p.extras().additive = false; p.extras().spread = 90; p.extras().gravity = {0, -3, 1};
        p.extras().damping_min = 0.5f; p.extras().damping_max = 2;
        p.extras().color_end = 0x123456; p.extras().puff_size_end = 1.25f; p.extras().no_depth_test = true;
        p.extras().particle_style = ParticleStyle::Water; p.extras().emission_shape = EmissionShape::Sphere; p.extras().emissionRadius = 0.25f;
        const auto bytes = encode_pack(d, error);
        Description back;
        check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes.back().more().amount == 64 && back.nodes.back().more().one_shot
              && !back.nodes.back().more().additive && back.nodes.back().more().particle_style == ParticleStyle::Water
              && back.nodes.back().more().emission_shape == EmissionShape::Sphere && back.nodes.back().more().emissionRadius == 0.25f
              && back.nodes.back().more().gravity.z == 1 && back.nodes.back().more().lifetime == 1.5f && back.nodes.back().more().damping_max == 2
              && back.nodes.back().more().color_end == 0x123456 && back.nodes.back().more().puff_size_end == 1.25f && back.nodes.back().more().no_depth_test,
              "pack keeps the particle fields");
        Description bad = d;
        bad.nodes.back().extras().amount = 0;
        Runtime r;
        check(!r.load(bad, error), "particles: amount 0 is rejected");
    }
}

void sceneTests(){
    std::string error;
    Description d;
    d.path = "res://menu.jetscene";
    d.nodes.push_back(node(1, -1, NodeType::Node3D, "Menu"));
    d.nodes[0].script = 0;
    d.scripts.push_back({"res://menu.jet", "extends Node3D\nvar frames := 0\nfunc _process(delta):\n\tframes += 1\n"
        "\tif frames == 3:\n\t\tprint(\"missing \", get_tree().change_scene_to_file(\"res://nope.jetscene\"))\n"
        "\t\tprint(\"go \", get_tree().change_scene_to_file(\"res://level.jetscene\"))\n", {}});
    SceneDesc level;
    level.path = "res://level.jetscene";
    level.nodes.push_back(node(1, -1, NodeType::Node3D, "Level"));
    auto cube = node(2, 0, NodeType::MeshInstance3D, "Cube");
    cube.script = 1;
    level.nodes.push_back(cube);
    d.scripts.push_back({"res://level.jet", "extends MeshInstance3D\nvar frames := 0\nfunc _ready():\n"
        "\tprint(\"level ready \", get_tree().current_scene.name)\nfunc _process(delta):\n\tframes += 1\n"
        "\tif frames == 2:\n\t\tget_tree().reload_current_scene()\n", {}});
    d.scenes.push_back(level);
    Runtime r;
    check(startScene(r, d), "multi-scene project starts");

    for(int i = 0; i < 3; ++i) r.update(1.0f / 60);

    const auto log = r.take_log();
    auto logged = [&](const std::string& text){
        return std::any_of(log.begin(), log.end(), [&](const LogLine& l){ return l.text.find(text) != std::string::npos; });
    };

    check(logged("missing 19") && logged("go 0") && logged("level ready Level") && r.current_scene() == "res://level.jetscene",
          "change_scene_to_file() switches at the end of the frame; unknown scenes return ERR_CANT_OPEN");
    NodeDesc state;
    check(r.node_state(2, state) && state.name == "Cube", "the new scene's nodes are live");

    for(int i = 0; i < 3; ++i) r.update(1.0f / 60);

    check(hasLog(r, "level ready Level", false), "reload_current_scene() starts the scene again");
    r.stop();
    check(r.current_scene() == "res://menu.jetscene" && r.node_state(1, state) && state.name == "Menu", "Stop goes back to the edited scene");
    const auto bytes = encode_pack(d, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.path == d.path && back.scenes.size() == 1
          && back.scenes[0].path == "res://level.jetscene" && back.scenes[0].nodes.size() == 2, "the package keeps every scene");
    Description clash = d;
    clash.scenes.push_back(level);
    check(!r.load(clash, error), "duplicate scene paths are rejected");

    //a package played in place, like the firmware: only the current scene stays decoded.
    Runtime packed;
    std::vector<ScriptDiagnostic> diagnostics;
    check(packed.load_pack(bytes.data(), bytes.size(), error) && packed.start(diagnostics), "a package starts from load_pack()");
    check(packed.description().nodes.empty() && packed.description().scenes[0].nodes.empty() && packed.node_count() == 1,
          "load_pack() keeps no scene nodes besides the live ones");

    for(int i = 0; i < 6; ++i) packed.update(1.0f / 60);

    check(packed.current_scene() == "res://level.jetscene" && packed.node_state(2, state) && state.name == "Cube"
          && hasLog(packed, "level ready Level", false), "scenes are read again from the package when entered and reloaded");
    packed.stop();
    check(packed.current_scene() == "res://menu.jetscene" && packed.node_state(1, state) && state.name == "Menu",
          "Stop rebuilds the starting scene from the package");

    //autoloads keep their state across scene changes and are reachable by name.
    Description game = d;
    game.scripts.push_back({"res://game.jet", "extends Node\nvar score := 0\nfunc _ready():\n\tprint(\"game ready\")\n", {}});
    game.autoloads.push_back({"Game", int32_t(game.scripts.size()) - 1});
    game.scripts[0].source = "extends Node3D\nfunc _ready():\n\tprint(\"menu ready\")\n\tGame.score = 7\n"
        "\tget_tree().change_scene_to_file(\"res://level.jetscene\")\n";
    game.scripts[1].source = "extends MeshInstance3D\nfunc _ready():\n"
        "\tprint(\"score \", Game.score, \" \", get_node(\"/root/Game\").score)\n";
    Runtime withGame;
    check(startScene(withGame, game), "a project with an autoload starts");
    withGame.update(1.0f / 60);
    const auto lines = withGame.take_log();
    auto indexOfLine = [&](const std::string& text){
        for(size_t i = 0; i < lines.size(); ++i) if(lines[i].text.find(text) != std::string::npos) return int(i);

        return -1;
    };

    check(indexOfLine("game ready") >= 0 && indexOfLine("game ready") < indexOfLine("menu ready"), "autoloads are ready before the scene");
    check(indexOfLine("score 7 7") >= 0, "an autoload keeps its state across a scene change (Game and /root/Game)");

    const auto gameBytes = encode_pack(game, error);
    Description gameBack;
    check(decode_pack(gameBytes.data(), gameBytes.size(), gameBack, error) && gameBack.autoloads.size() == 1
          && gameBack.autoloads[0].name == "Game", "the package keeps the autoloads (scripts compiled with their names)");
    Description badAutoload = game;
    badAutoload.autoloads.push_back({"Input", 0});
    check(!r.load(badAutoload, error), "an autoload can not be called Input");
}

void spriteTests(){
    std::string error;
    //a 4×2 sheet of two frames: frame 0 is red then green, frame 1 is blue.
    //RGBA bytes, little endian
    const uint32_t red = 0xff0000ff, green = 0xff00ff00, blue = 0xffff0000;
    const std::vector<uint32_t> rgba = {red, green, blue, blue, red, green, blue, blue};
    TextureAsset sheet;
    check(makeTexture("res://sheet.png", 4, 2, reinterpret_cast<const uint8_t*>(rgba.data()), sheet, error), "sprite sheet converts");
    Description d;
    d.nodes.push_back(node(1, -1, NodeType::Node3D, "World"));
    auto camera = node(2, 0, NodeType::Camera3D, "Camera3D");
    camera.position = {0, 0, 3}; camera.extras().current = true;
    d.nodes.push_back(camera);
    auto sprite = node(3, 0, NodeType::Sprite3D, "Sprite3D");
    sprite.texture = 0; sprite.hframes = 2; sprite.pixel_size = 0.5f; sprite.color = 0xffffff;
    d.nodes.push_back(sprite);
    d.textures.push_back(sheet);
    auto pixel = [](Runtime& r, int dx){ r.render(); return r.pixels()[size_t(r.height() / 2) * size_t(r.width()) + size_t(r.width() / 2 + dx)]; };
    Runtime r;
    check(r.load(d, error), "a Sprite3D scene loads");
    check(pixel(r, -6) == rgb565(0xff0000) && pixel(r, 6) == rgb565(0x00ff00), "Sprite3D shows frame 0 of the sheet, unlit");
    Description flipped = d;
    flipped.nodes[2].flip_h = true;
    check(r.load(flipped, error) && pixel(r, -6) == rgb565(0x00ff00) && pixel(r, 6) == rgb565(0xff0000), "flip_h mirrors the frame");
    Description scripted = d;
    scripted.scripts.push_back({"res://car.jet", "extends Sprite3D\nfunc _process(delta):\n\tframe = 1\n", {}});
    scripted.nodes[2].script = 0;
    std::vector<ScriptDiagnostic> diagnostics;
    check(r.load(scripted, error) && r.start(diagnostics), "a Sprite3D script starts");
    r.update(1.0f / 60);
    check(pixel(r, -6) == rgb565(0x0000ff) && pixel(r, 6) == rgb565(0x0000ff), "a script changes the frame");
    Description wrong = d;
    wrong.nodes[2].frame = 2;
    check(!r.load(wrong, error), "a frame past hframes × vframes is rejected");
    const auto bytes = encode_pack(flipped, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[2].type == NodeType::Sprite3D && back.nodes[2].hframes == 2
          && back.nodes[2].flip_h && back.nodes[2].pixel_size == 0.5f, "the package keeps the Sprite3D fields");
}

// Only the node types that use them get the extra fields and the body state.
void memoryTests(){
    std::string error;
    Description d = floorScene();
    addBody(d, 10, NodeType::RigidBody3D, "Ball", {0, 3, 0}, shape(0, 0, CollisionKind::Sphere));
    auto camera = node(30, 0, NodeType::Camera3D, "Camera3D");
    camera.position = {0, 2, 8}; camera.extras().current = true;
    d.nodes.push_back(camera);

    for(uint32_t i = 0; i < 20; ++i){
        const std::string name = "Cube" + std::to_string(i);
        auto cube = node(40 + i, 0, i % 2 ? NodeType::MeshInstance3D : NodeType::Sprite3D, name.c_str());
        cube.position = {float(i) - 10, 1, 0};
        d.nodes.push_back(cube);
    }

    //through a package, as on the device.
    const auto bytes = encode_pack(d, error);
    Runtime r;
    std::vector<ScriptDiagnostic> diagnostics;
    check(r.load_pack(bytes.data(), bytes.size(), error) && r.start(diagnostics), "scene for the memory check starts");

    for(int i = 0; i < 30; ++i) r.update(1.0f / 60);

    r.render();
    //floor, ball, their shapes and the camera have extra fields; floor and ball are the bodies.
    //nodes live in blocks of 8
    const size_t slots = (r.node_count() + 7) / 8 * 8;
    check(r.nodeBytes() == slots * sizeof(Runtime::Live) + 5 * sizeof(NodeExtras) + 2 * sizeof(Runtime::Motion),
          "meshes and sprites keep no extra fields or body state");

    //the board estimate counts the device's half-width fields whatever this build draws.
    //the editor estimates a loaded description: a package keeps only the scene being played.
    Runtime full;
    check(full.load(d, error), "scene for the estimate loads");
    const auto report = full.estimateMemory(false);
    check(report.field == size_t(DefaultWidth / 2) * (DefaultHeight / 2) * 2 && report.frames > report.field,
          "estimate counts device-sized field buffers");
    check(report.scenes.size() == 1 && report.largestScene() == report.scenes[0].total() && report.scenes[0].meshes > 0,
          "estimate covers the scene and its meshes");

    //identical meshes share their geometry; palette textures read in place cost only their palette.
    auto estimate = [&](bool varied, bool in_place){
        Description e = floorScene();

        for(uint32_t i = 0; i < 10; ++i){
            const std::string name = "Cube" + std::to_string(i);
            auto cube = node(40 + i, 0, NodeType::MeshInstance3D, name.c_str());

            if(varied) cube.scale = {1.0f + float(i), 1, 1};

            cube.texture = 0;
            e.nodes.push_back(cube);
        }

        std::vector<uint8_t> pixels(64 * 64 * 4, 255);
        TextureAsset texture;
        makeTexture("res://t.png", 64, 64, pixels.data(), texture, error);
        e.textures.push_back(std::move(texture));
        Runtime other;
        check(other.load(e, error), "scene for the estimate loads");
        return other.estimateMemory(in_place);
    };

    check(estimate(true, false).scenes[0].meshes > estimate(false, false).scenes[0].meshes, "identical meshes share geometry in the estimate");
    check(estimate(false, true).textures + 64 * 64 / 2 < estimate(false, false).textures, "palette textures read in place cost less");

    //emitters keep only their amount of particles; streaks also need Jet's shared pool of 200.
    auto particles = [&](ParticleStyle style){
        Description e = floorScene();
        auto emitter = node(50, 0, NodeType::CPUParticles3D, "Smoke");
        emitter.extras().amount = 8;
        emitter.extras().particle_style = style;
        e.nodes.push_back(emitter);
        Runtime other;
        other.load(e, error);
        return other.estimateMemory(false).scenes[0].particles;
    };

    check(particles(ParticleStyle::Puff) < 512 && particles(ParticleStyle::Sparks) > 7000 && particles(ParticleStyle::Sparks) < 8000,
          "particle memory follows the amount");
}

// 2D bodies, areas and shapes: the 3D physics on the canvas plane, in pixels with y down.
void physics2dTests(){
    auto shape2d = [](CollisionKind kind, Vec3 size, float radius = 10, float height = 30){
        NodeDesc n = node(0, 0, NodeType::CollisionShape2D, "Shape");
        n.extras().collision = kind; n.extras().boxSize = size; n.extras().radius = radius; n.extras().height = height;
        return n;
    };

    //a 2000 px wide ground with its top at y = 400.
    auto groundScene = [&](){
        Description d;
        d.nodes.push_back(node(1, -1, NodeType::Node2D, "World"));
        addBody(d, 2, NodeType::StaticBody2D, "Ground", {0, 420, 0}, shape2d(CollisionKind::Box, {2000, 40, 0}));
        return d;
    };

    auto logged = [](Runtime& r, const std::string& text){
        const auto log = runLog(r);
        return std::find(log.begin(), log.end(), text) != log.end();
    };

    //a ball falls down the screen onto the ground, through a 3D floor it never meets.
    {
        Description d = groundScene();
        addBody(d, 10, NodeType::RigidBody2D, "Ball", {0, -50, 0}, shape2d(CollisionKind::Sphere, {20, 20, 0}, 10));
        addBody(d, 20, NodeType::StaticBody3D, "Floor3D", {0, 0, 0}, shape(0, 0, CollisionKind::Box, {1000, 1, 1000}));
        Runtime r;
        check(startScene(r, d), "2D physics scene starts");
        simulate(r, 0.3f);
        check(positionOf(r, 10).y > -20, "a RigidBody2D falls towards +y (980 px/s²)");
        simulate(r, 4);
        check(std::abs(positionOf(r, 10).y - 390) < 1.5f && std::abs(positionOf(r, 10).x) < 0.5f, "the ball rests on the 2D ground, through the 3D floor");
    }

    //a character that walks right under gravity; it can jump once at the start.
    const char* walker = "extends CharacterBody2D\n@export var jump := 0.0\nvar landed := false\n"
        "func _ready():\n\tvelocity.y = -jump\n"
        "func _physics_process(delta):\n\tvelocity.y += 980 * delta\n\tvelocity.x = 60\n\tmove_and_slide()\n"
        "\tif is_on_floor() and not landed:\n\t\tlanded = true\n\t\tprint(\"landed \", get_floor_normal().is_equal_approx(Vector2.UP), \" \", velocity is Vector2)\n";
    {
        Description d = groundScene();
        const int c = addBody(d, 10, NodeType::CharacterBody2D, "Player", {0, 300, 0}, shape2d(CollisionKind::Capsule, {20, 20, 0}, 10, 30));
        d.scripts.push_back({"res://walker.jet", walker, {}});
        d.nodes[size_t(c)].script = 0;
        Runtime r;
        check(startScene(r, d), "2D character scene starts");
        simulate(r, 2);
        check(std::abs(positionOf(r, 10).y - 385) < 1 && std::abs(positionOf(r, 10).x - 120) < 4, "a CharacterBody2D walks on the ground");
        check(logged(r, "landed true true"), "is_on_floor(), get_floor_normal() is Vector2.UP, velocity is a Vector2");
    }

    //jumping from the ground under a platform: through it when it is one-way, against it otherwise.
    for(bool oneWay : {true, false}){
        Description d = groundScene();
        const int c = addBody(d, 10, NodeType::CharacterBody2D, "Player", {0, 385, 0}, shape2d(CollisionKind::Capsule, {20, 20, 0}, 10, 30));
        auto platform = shape2d(CollisionKind::Box, {400, 10, 0});
        platform.extras().oneWay = oneWay;
        addBody(d, 30, NodeType::StaticBody2D, "Platform", {0, 300, 0}, platform);
        d.scripts.push_back({"res://walker.jet", walker, {}});
        d.nodes[size_t(c)].script = 0;
        d.nodes[size_t(c)].overrides.push_back({"jump", jetscript::Value(600.0)});
        Runtime r;
        startScene(r, d);
        simulate(r, 2);
        const float y = positionOf(r, 10).y;
        check(oneWay ? std::abs(y - 280) < 1 : std::abs(y - 385) < 1,
              oneWay ? "a one-way platform lets a jump through and holds the landing" : "a solid platform stops the jump");
    }

    //areas: a ball falls through a zone, a moving area hits it; each sees the other kind.
    {
        Description d = groundScene();
        addBody(d, 10, NodeType::RigidBody2D, "Ball", {0, 100, 0}, shape2d(CollisionKind::Sphere, {20, 20, 0}, 10));
        const int zone = addBody(d, 20, NodeType::Area2D, "Zone", {0, 200, 0}, shape2d(CollisionKind::Box, {100, 20, 0}));
        const int bullet = addBody(d, 30, NodeType::Area2D, "Bullet", {-200, 200, 0}, shape2d(CollisionKind::Sphere, {20, 20, 0}, 4));
        d.scripts.push_back({"res://zone.jet", "extends Area2D\nfunc _on_body_entered(body):\n\tprint(\"in \", body.name)\n"
            "func _on_body_exited(body):\n\tprint(\"out \", body.name)\n"
            "func _on_area_entered(area):\n\tprint(\"hit \", area.name, \" \", get_overlapping_areas().size(), \" \", overlaps_area(area))\n", {}});
        d.scripts.push_back({"res://bullet.jet", "extends Area2D\nfunc _physics_process(delta):\n\tposition.x += 300 * delta\n", {}});
        d.nodes[size_t(zone)].script = 0;
        d.nodes[size_t(bullet)].script = 1;
        Runtime r;
        check(startScene(r, d), "2D area scene starts");
        simulate(r, 2);
        const auto log = runLog(r);
        auto has = [&](const char* text){ return std::find(log.begin(), log.end(), text) != log.end(); };
        check(has("in Ball") && has("out Ball"), "Area2D calls _on_body_entered and _on_body_exited");
        check(has("hit Bullet 1 true"), "Area2D sees other areas: _on_area_entered, get_overlapping_areas(), overlaps_area()");
    }

    //validation: 2D shapes are in pixels and belong to 2D bodies.
    {
        Description d = groundScene();
        d.nodes.back().extras().boxSize = {200000, 10, 0};
        std::string error;
        Runtime r;
        check(!r.load(d, error), "a 2D shape over 100000 px is refused");
    }
}

// PackedScene.instantiate(), add_child(), remove_child() and freeing what was spawned.
void instancingTests(){
    std::string error;
    auto logged = [](const std::vector<LogLine>& log, const std::string& text){
        return std::any_of(log.begin(), log.end(), [&](const LogLine& l){ return l.text.find(text) != std::string::npos; });
    };

    //a world that spawns a bullet a frame; each bullet (with a particle emitter) frees itself after 5 frames.
    Description d = floorScene();
    d.path = "res://main.jetscene";
    auto camera = node(4, 0, NodeType::Camera3D, "Camera3D");
    camera.position = {0, 2, 8}; camera.extras().current = true;
    d.nodes.push_back(camera);
    d.nodes[0].script = 0;
    d.scripts.push_back({"res://spawner.jet", "extends Node3D\nvar bullet = preload(\"res://bullet.jetscene\")\n"
        "var spawned := 0\nvar readied := 0\nvar names := {}\nfunc _process(delta):\n"
        "\tif spawned < 30:\n\t\tvar b = bullet.instantiate()\n\t\tb.position = Vector3(spawned % 5 - 2, 1, 0)\n"
        "\t\tadd_child(b)\n\t\tnames[b.name] = true\n\t\tspawned += 1\n"
        "\telif spawned == 30 and get_child_count() == 2:\n\t\tprint(\"all freed \", readied, \" names \", names.size())\n"
        "\t\tspawned = 31\n", {}});
    SceneDesc bullet;
    bullet.path = "res://bullet.jetscene";
    bullet.nodes.push_back(node(1, -1, NodeType::MeshInstance3D, "Bullet"));
    bullet.nodes[0].script = 1;
    bullet.nodes[0].scale = {0.3f, 0.3f, 0.3f};
    auto sparks = node(2, 0, NodeType::CPUParticles3D, "Sparks");
    sparks.extras().amount = 4;
    bullet.nodes.push_back(sparks);
    d.scenes.push_back(bullet);
    d.scripts.push_back({"res://bullet.jet", "extends MeshInstance3D\nvar age := 0\nfunc _ready():\n\tget_parent().readied += 1\n"
        "func _process(delta):\n\tage += 1\n\tif age == 5:\n\t\tqueue_free()\n", {}});

    //played from a package too, where the bullet scene is read from it at each instantiate().
    const auto bytes = encode_pack(d, error);

    for(int packed = 0; packed < 2; ++packed){
        Runtime r;
        std::vector<ScriptDiagnostic> diagnostics;
        const bool started = packed ? r.load_pack(bytes.data(), bytes.size(), error) && r.start(diagnostics) : startScene(r, d);
        check(started, "a scene that spawns scenes starts");
        const size_t base = r.node_count();
        int most = 0, drawn = 0;
        std::vector<LogLine> log;

        for(int i = 0; i < 60; ++i){
            r.update(1.0f / 60);
            r.render();
            most = std::max(most, int(r.node_count()));
            drawn = std::max(drawn, r.triangles());

            for(auto& line : r.take_log()) log.push_back(line);
        }

        check(logged(log, "all freed 30 names ") && !logged(log, "names 1\n") && r.node_count() == base && most > int(base) + 4
              && most <= int(base) + 14 && drawn > 0 && r.liveParticles() == 0,
              packed ? "spawned scenes from a package are ready once, drawn, freed with their children, and leave nothing behind"
                     : "spawned scenes are ready once, get distinct names, are drawn, freed with their children, and leave nothing behind");
    }

    //outside the tree nothing runs or shows; add_child() under a later node; remove_child() and back; errors.
    Description t = scene();
    t.path = "res://main.jetscene";
    t.nodes[0].script = 0;
    t.scripts.push_back({"res://tree.jet", "extends Node3D\nvar scene = preload(\"res://thing.jetscene\")\n"
        "var orphan\nvar a\nvar b\nvar frames := 0\nfunc _ready():\n\torphan = scene.instantiate()\n\ta = scene.instantiate()\n"
        "\tb = scene.instantiate()\n\tb.position = Vector3(1, 0, 0)\n\ta.position = Vector3(0, 2, 0)\n\tb.add_child(a)\n"
        "\tadd_child(b)\n\tprint(\"missing \", load(\"res://nope.jetscene\") == null)\n\tadd_child(b)\n"
        "func _process(delta):\n\tframes += 1\n"
        "\tif frames == 2:\n\t\tprint(\"global \", (a.global_position - Vector3(1, 2, 0)).length() < 0.001, \" \", a.get_parent() == b)\n"
        "\t\tremove_child(b)\n\t\tprint(\"removed \", b.get_parent() == null)\n"
        "\tif frames == 4:\n\t\tadd_child(b)\n"
        "\tif frames == 6:\n\t\tprint(\"orphan \", orphan.processed, \" b \", b.processed, \" a \", a.processed)\n", {}});
    SceneDesc thing;
    thing.path = "res://thing.jetscene";
    thing.nodes.push_back(node(1, -1, NodeType::MeshInstance3D, "Thing"));
    thing.nodes[0].script = 1;
    t.scenes.push_back(thing);
    t.scripts.push_back({"res://thing.jet", "extends MeshInstance3D\nvar processed := 0\nfunc _process(delta):\n\tprocessed += 1\n", {}});
    Runtime r;
    check(startScene(r, t), "a scene that builds a subtree starts");
    std::vector<LogLine> log = r.take_log();

    for(int i = 0; i < 6; ++i){
        r.update(1.0f / 60);

        for(auto& line : r.take_log()) log.push_back(line);
    }

    check(logged(log, "missing true") && logged(log, "Resource file not found: res://nope.jetscene")
          && logged(log, "already has a parent"), "load() of a missing scene is null; add_child() twice is an error");
    check(logged(log, "global true true") && logged(log, "removed true"), "add_child() builds subtrees and reparents in any order");
    check(logged(log, "orphan 0 b 3 a 3"), "nodes outside the tree do not run; remove_child() pauses them until add_child()");

    //an instanced rigid body falls on the floor like one of the scene.
    Description f = floorScene();
    f.path = "res://main.jetscene";
    f.nodes[0].script = 0;
    f.scripts.push_back({"res://drop.jet", "extends Node3D\nvar ball\nvar frames := 0\nfunc _ready():\n"
        "\tball = preload(\"res://ball.jetscene\").instantiate()\n\tadd_child(ball)\n"
        "func _process(delta):\n\tframes += 1\n\tif frames == 120:\n\t\tprint(\"rest \", abs(ball.position.y - 0.5) < 0.05)\n", {}});
    SceneDesc ball;
    ball.path = "res://ball.jetscene";
    auto body = node(1, -1, NodeType::RigidBody3D, "Ball");
    body.position = {0, 3, 0};
    ball.nodes.push_back(body);
    ball.nodes.push_back(shape(2, 0, CollisionKind::Sphere));
    f.scenes.push_back(ball);
    Runtime fall;
    check(startScene(fall, f), "a scene that drops an instanced body starts");

    for(int i = 0; i < 120; ++i) fall.update(1.0f / 60);

    check(hasLog(fall, "rest true", false), "an instanced RigidBody3D collides with the scene");
}

// Node2D, Sprite2D, AnimatedSprite2D and Camera2D: drawn over the 3D scene, in canvas pixels.
void twodTests(){
    std::string error;
    //a 4x2 sheet of two frames: frame 0 is red then green, frame 1 is blue.
    const uint32_t red = 0xff0000ff, green = 0xff00ff00, blue = 0xffff0000;
    const std::vector<uint32_t> rgba = {red, green, blue, blue, red, green, blue, blue};
    TextureAsset sheet;
    check(makeTexture("res://sheet.png", 4, 2, reinterpret_cast<const uint8_t*>(rgba.data()), sheet, error), "2D sheet converts");
    const uint16_t r565 = rgb565(0xff0000), g565 = rgb565(0x00ff00), b565 = rgb565(0x0000ff);
    auto at = [](Runtime& r, int x, int y){ r.render(); return r.pixels()[size_t(y) * size_t(r.width()) + size_t(x)]; };

    //a 2x2 frame at 10x: 20x20 pixels, red on the left, green on the right.
    Description d;
    d.nodes.push_back(node(1, -1, NodeType::Node2D, "World"));
    auto ship = node(2, 0, NodeType::Sprite2D, "Ship");
    ship.texture = 0; ship.hframes = 2; ship.color = 0xffffff; ship.position = {100, 80, 0}; ship.scale = {10, 10, 1};
    d.nodes.push_back(ship);
    d.textures.push_back(sheet);
    Runtime r;
    check(r.load(d, error), "a 2D scene loads");
    check(at(r, 95, 80) == r565 && at(r, 105, 80) == g565 && at(r, 85, 80) != r565 && at(r, 115, 80) != g565,
          "Sprite2D draws its frame centred on its position");
    //the editor's 2D view: zoom 2 from (50, 40), so the 20 px sprite spans 80-120 on the screen; no 3D.
    {
        r.set_editor_canvas(true, 2, {50, 40, 0});
        check(at(r, 85, 80) == r565 && at(r, 115, 80) == g565 && at(r, 75, 80) != r565 && r.pick(85, 80) == 2,
              "the editor's 2D view moves and zooms the canvas; picking follows it");
        r.set_editor_canvas(false);
        check(at(r, 95, 80) == r565, "back to the game's view of the canvas");
        Runtime world;
        check(world.load(scene(), error), "3D scene loads");
        world.set_editor_canvas(true);
        check(lit(frame(world)) == 0, "the 2D view leaves the 3D world out");
        //a Label at text scale 2 seen at zoom 0.5 shrinks to scale 1 (not to whole pixels only).
        Description hud;
        hud.nodes.push_back(node(1, -1, NodeType::Control, "HUD"));
        auto label = node(2, 0, NodeType::Label, "Score");
        label.position = {40, 20, 0}; label.extras().text = "HI"; label.extras().text_scale = 2; label.color = 0xffffff;
        hud.nodes.push_back(label);
        Runtime ui;
        check(ui.load(hud, error), "HUD loads");
        ui.set_editor_canvas(true, 0.5f, {});
        frame(ui);
        int x = 0, y = 0, w = 0, h = 0;
        check(ui.drawn_rect(2, x, y, w, h) && x == 20 && y == 10 && w == 2 * 7 && h == 15, "Labels follow the 2D view's zoom");
        const auto pixels = frame(ui);
        check(std::count(pixels.begin(), pixels.end(), rgb565(0xffffff)) > 20, "zoomed Labels are drawn");
    }

    auto variant = [&](Runtime& x, auto change){
        Description v = d;
        change(v);
        x.load(v, error);
    };

    Runtime flipped;
    variant(flipped, [](Description& v){ v.nodes[1].flip_h = true; });
    check(at(flipped, 95, 80) == g565 && at(flipped, 105, 80) == r565, "flip_h mirrors the frame");
    Runtime corner;
    variant(corner, [](Description& v){ v.nodes[1].centered = false; v.nodes[1].offset[0] = 2; });
    check(at(corner, 125, 85) == r565 && at(corner, 135, 85) == g565, "centered off and offset (in the node's scaled space) move the frame");
    Runtime turned;
    variant(turned, [](Description& v){ v.nodes[1].rotation.z = 90; });
    check(at(turned, 100, 75) == r565 && at(turned, 100, 85) == g565 && at(turned, 95, 80) != r565,
          "rotation turns the sprite clockwise, as y grows downwards");
    Runtime moved;
    variant(moved, [](Description& v){ v.nodes[0].position = {50, 0, 0}; });
    check(at(moved, 145, 80) == r565 && at(moved, 95, 80) != r565, "a child moves with its Node2D parent");
    Runtime hidden;
    variant(hidden, [](Description& v){ v.nodes[0].visible = false; });
    check(at(hidden, 95, 80) != r565, "a hidden Node2D hides its children");

    //draw order: z_index first, then the tree.
    Runtime layered;
    variant(layered, [](Description& v){
        auto cover = v.nodes[1];
        cover.id = 3; cover.name = "Cover"; cover.frame = 1;
        v.nodes.push_back(cover);
    });

    check(at(layered, 95, 80) == b565, "a later sibling covers an earlier one");
    Runtime raised;
    variant(raised, [](Description& v){
        v.nodes[1].z_index = 1;
        auto cover = v.nodes[1];
        cover.id = 3; cover.name = "Cover"; cover.frame = 1; cover.z_index = 0;
        v.nodes.push_back(cover);
    });

    check(at(raised, 95, 80) == r565, "z_index draws in front of later siblings");

    //the current Camera2D shows its position at the screen centre; zoom scales.
    Runtime followed;
    variant(followed, [](Description& v){
        v.nodes[1].position = {1000, 1000, 0};
        auto camera = node(3, 0, NodeType::Camera2D, "Camera2D");
        camera.position = {1000, 1000, 0}; camera.extras().current = true; camera.extras().zoom[0] = camera.extras().zoom[1] = 2;
        v.nodes.push_back(camera);
    });

    const int cx = Width / 2, cy = Height / 2;
    check(at(followed, cx - 15, cy) == r565 && at(followed, cx + 15, cy) == g565 && at(followed, cx - 25, cy) != r565,
          "Camera2D centres the view on itself, zoom scales it");

    //animations, autoplay and the script API.
    Description a = d;
    a.nodes[1].type = NodeType::AnimatedSprite2D;
    a.nodes[1].extras().animations = "spin 0-1 10, hit 1 5 once";
    a.nodes[1].script = 0;
    a.scripts.push_back({"res://ship.jet", "extends AnimatedSprite2D\nvar frames := 0\nfunc _ready():\n"
        "\tposition = Vector2(30, 40)\n\trotation = PI / 2\n\tget_parent().position = Vector2(50, 0)\n"
        "\tprint(\"pos \", position, \" deg \", round(rotation_degrees), \" global \", global_position, \" anim \", animation, \" \", is_playing())\n"
        "func _process(delta):\n\tframes += 1\n\tif frames == 9:\n\t\tprint(\"frame \", frame)\n\t\tplay(\"hit\")\n"
        "\tif frames == 30:\n\t\tprint(\"hit \", frame, \" \", is_playing())\n", {}});
    Runtime animated;
    std::vector<ScriptDiagnostic> diagnostics;
    check(animated.load(a, error) && animated.start(diagnostics), "an AnimatedSprite2D scene starts");

    for(int i = 0; i < 30; ++i) animated.update(1.0f / 60);

    check(hasLog(animated, "pos (30.0, 40.0) deg 90.0 global (80.0, 40.0) anim spin true", false), "Node2D properties are Vector2s and radians; autoplay starts the first animation");
    Description bad = a;
    bad.nodes[1].extras().animations = "spin 0-5 10";
    check(!animated.load(bad, error), "animations past the sheet's frames are rejected");

    Runtime timing;
    check(timing.load(a, error) && timing.start(diagnostics), "the animation scene starts again");
    std::vector<LogLine> log;

    for(int i = 0; i < 30; ++i){
        timing.update(1.0f / 60);

        for(auto& line : timing.take_log()) log.push_back(line);
    }

    auto logged = [&](const std::string& text){
        return std::any_of(log.begin(), log.end(), [&](const LogLine& l){ return l.text.find(text) != std::string::npos; });
    };

    check(logged("frame 1") && logged("hit 1 false"), "animations advance at their fps; a once animation stops on its last frame");

    //the package keeps the 2D fields.
    Description packed = a;
    packed.nodes[1].z_index = -3; packed.nodes[1].centered = false; packed.nodes[1].offset[1] = 7;
    auto camera = node(3, 0, NodeType::Camera2D, "Camera2D");
    camera.extras().current = true; camera.extras().zoom[0] = 3;
    packed.nodes.push_back(camera);
    const auto bytes = encode_pack(packed, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[1].type == NodeType::AnimatedSprite2D
          && back.nodes[1].z_index == -3 && !back.nodes[1].centered && back.nodes[1].offset[1] == 7
          && back.nodes[1].more().animations == "spin 0-1 10, hit 1 5 once" && back.nodes[2].more().zoom[0] == 3
          && back.nodes[2].more().current, "the package keeps the 2D fields");
}

// Godot's signals on engine nodes, and the Timer.
void signalTests(){
    std::string error;
    auto count = [](const std::vector<std::string>& log, const std::string& text){ return std::count(log.begin(), log.end(), text); };
    auto errors = [](const std::vector<std::string>& log){
        return std::count_if(log.begin(), log.end(), [](const std::string& line){ return line.rfind("E ", 0) == 0; });
    };

    //a repeating Timer that autostarts, and a one-shot one started from a script.
    {
        Description d;
        d.nodes.push_back(node(1, -1, NodeType::Node, "Main"));
        auto every = node(2, 0, NodeType::Timer, "Every");
        every.extras().lifetime = 0.5f; every.extras().autoplay = true;
        d.nodes.push_back(every);
        auto once = node(3, 0, NodeType::Timer, "Once");
        once.extras().lifetime = 5; once.extras().one_shot = true; once.extras().autoplay = false;
        d.nodes.push_back(once);
        d.nodes[0].script = 0;
        d.scripts.push_back({"res://main.jet",
            "extends Node\nvar ticks := 0\n"
            "func _ready():\n\t$Every.timeout.connect(_on_every)\n\t$Once.timeout.connect(_on_once)\n"
            "\tprint(\"before \", $Once.is_stopped(), \" \", $Every.is_stopped())\n"
            "\t$Once.start(0.2)\n\tprint(\"once \", $Once.wait_time, \" \", $Once.is_stopped())\n"
            "func _on_every():\n\tticks += 1\n\tprint(\"tick \", ticks)\n"
            "\tif ticks == 3:\n\t\t$Every.stop()\n\t\tprint(\"stopped \", $Every.is_stopped(), \" \", $Every.time_left)\n"
            "func _on_once():\n\tprint(\"once done \", $Once.is_stopped())\n", {}});
        Runtime r;
        check(startScene(r, d), "Timer scene starts");
        simulate(r, 3);
        const auto log = runLog(r);
        check(count(log, "before true false") == 1, "autostart starts a Timer, the others wait for start()");
        check(count(log, "once 0.2 false") == 1, "start(time) sets wait_time and starts the Timer");
        check(count(log, "tick 1") == 1 && count(log, "tick 3") == 1 && count(log, "tick 4") == 0,
              "a repeating Timer emits timeout every wait_time until stop()");
        check(count(log, "stopped true 0.0") == 1, "after stop(): is_stopped() and time_left 0");
        check(count(log, "once done true") == 1, "a one-shot Timer emits timeout once and stops");
        check(errors(log) == 0, "no errors from the Timer scene");

        const auto bytes = encode_pack(d, error);
        Description back;
        check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[1].type == NodeType::Timer
              && back.nodes[1].more().lifetime == 0.5f && back.nodes[1].more().autoplay && back.nodes[2].more().one_shot,
              "the package keeps a Timer's wait_time, autostart and one_shot");
        Description bad = d;
        bad.nodes[1].extras().lifetime = 0;
        check(!r.load(bad, error), "a Timer's wait_time must be positive");
    }

    //area signals reach any node; a script connected to its own _on_body_entered runs it once.
    {
        auto rect = [](float w, float h){
            NodeDesc n = node(0, 0, NodeType::CollisionShape2D, "Shape");
            n.extras().boxSize = {w, h, 0};
            return n;
        };

        auto circle = [](float radius){
            NodeDesc n = node(0, 0, NodeType::CollisionShape2D, "Shape");
            n.extras().collision = CollisionKind::Sphere; n.extras().boxSize = {20, 20, 0}; n.extras().radius = radius;
            return n;
        };

        Description d;
        d.nodes.push_back(node(1, -1, NodeType::Node2D, "World"));
        addBody(d, 2, NodeType::StaticBody2D, "Ground", {0, 420, 0}, rect(2000, 40));
        addBody(d, 10, NodeType::RigidBody2D, "Ball", {0, 100, 0}, circle(10));
        addBody(d, 20, NodeType::Area2D, "Zone", {0, 200, 0}, rect(100, 20));
        const int own = addBody(d, 30, NodeType::Area2D, "Own", {0, 300, 0}, rect(100, 20));
        d.nodes[0].script = 0;
        d.nodes[size_t(own)].script = 1;
        d.scripts.push_back({"res://world.jet", "extends Node2D\nfunc _ready():\n\t$Zone.body_entered.connect(_on_zone)\n"
            "\t$Zone.body_exited.connect(_on_zone_left)\nfunc _on_zone(body):\n\tprint(\"zone \", body.name)\n"
            "func _on_zone_left(body):\n\tprint(\"left \", body.name)\n", {}});
        d.scripts.push_back({"res://own.jet", "extends Area2D\nfunc _ready():\n\tbody_entered.connect(_on_body_entered)\n"
            "func _on_body_entered(body):\n\tprint(\"own \", body.name)\n", {}});
        Runtime r;
        check(startScene(r, d), "area signal scene starts");
        simulate(r, 2);
        const auto log = runLog(r);
        check(count(log, "zone Ball") == 1 && count(log, "left Ball") == 1, "Area2D's body_entered and body_exited reach a node connected to them");
        check(count(log, "own Ball") == 1, "an area's _on_body_entered connected to its own signal runs once");
    }

    //animation_finished, the particles' finished, and connections to a freed node are dropped.
    {
        const uint32_t red = 0xff0000ff, blue = 0xffff0000;
        const std::vector<uint32_t> rgba = {red, blue, red, blue};
        TextureAsset sheet;
        check(makeTexture("res://sheet.png", 2, 2, reinterpret_cast<const uint8_t*>(rgba.data()), sheet, error), "sheet converts");
        Description d;
        d.nodes.push_back(node(1, -1, NodeType::Node, "Main"));
        auto ship = node(2, 0, NodeType::AnimatedSprite2D, "Ship");
        ship.texture = 0; ship.hframes = 2; ship.extras().animations = "hit 0-1 10 once";
        d.nodes.push_back(ship);
        auto burst = node(3, 0, NodeType::CPUParticles3D, "Burst");
        burst.extras().one_shot = true; burst.extras().lifetime = 0.2f; burst.extras().amount = 4;
        d.nodes.push_back(burst);
        auto timer = node(4, 0, NodeType::Timer, "Timer");
        timer.extras().lifetime = 0.1f; timer.extras().autoplay = true;
        d.nodes.push_back(timer);
        d.nodes.push_back(node(5, 0, NodeType::Node2D, "Gone"));
        d.textures.push_back(sheet);
        d.nodes[0].script = 0;
        d.scripts.push_back({"res://main.jet", "extends Node\nfunc _ready():\n"
            "\t$Ship.animation_finished.connect(_on_ship)\n\t$Burst.finished.connect(_on_burst)\n"
            "\t$Timer.timeout.connect($Gone.hide)\n\t$Gone.queue_free()\n"
            "func _on_ship():\n\tprint(\"ship done \", $Ship.frame)\nfunc _on_burst():\n\tprint(\"burst done\")\n", {}});
        Runtime r;
        check(startScene(r, d), "signal scene starts");
        simulate(r, 1);
        const auto log = runLog(r);
        check(count(log, "ship done 1") == 1, "AnimatedSprite2D emits animation_finished at the end of a \"once\" animation");
        check(count(log, "burst done") == 1, "a one-shot CPUParticles3D emits finished");
        check(errors(log) == 0, "a freed node's connections are dropped with it");
    }

    //connections made in the editor: the scene's own, and those of an instantiated scene, through a package.
    {
        Description d;
        d.nodes.push_back(node(1, -1, NodeType::Node, "Main"));
        auto timer = node(2, 0, NodeType::Timer, "Timer");
        timer.extras().lifetime = 0.1f; timer.extras().autoplay = true;
        d.nodes.push_back(timer);
        d.nodes[0].script = 0;
        d.scripts.push_back({"res://main.jet", "extends Node\nvar ticks := 0\nvar part = preload(\"res://part.jetscene\")\n"
            "func _ready():\n\tprint(\"ready \", $Timer.timeout.is_connected(_on_timer_timeout))\n"
            "func _on_timer_timeout():\n\tticks += 1\n\tif ticks == 3:\n\t\tadd_child(part.instantiate())\n"
            "func _on_first():\n\tprint(\"first\")\n", {}});
        d.connections.push_back({1, 0, "timeout", "_on_timer_timeout", 0});
        d.connections.push_back({1, 0, "timeout", "_on_first", 4});
        d.connections.push_back({1, 0, "timeout", "_missing", 0});
        SceneDesc part;
        part.path = "res://part.jetscene";
        part.nodes.push_back(node(1, -1, NodeType::Node, "Part"));
        auto clock = node(2, 0, NodeType::Timer, "Clock");
        clock.extras().lifetime = 0.05f; clock.extras().autoplay = true; clock.extras().one_shot = true;
        part.nodes.push_back(clock);
        part.nodes[0].script = 1;
        part.connections.push_back({1, 0, "timeout", "_on_clock_timeout", 0});
        d.scenes.push_back(part);
        d.scripts.push_back({"res://part.jet", "extends Node\nfunc _on_clock_timeout():\n\tprint(\"part \", name)\n", {}});

        const auto bytes = encode_pack(d, error);
        Description back;
        check(decode_pack(bytes.data(), bytes.size(), back, error) && back.connections.size() == 3 && back.connections[1].flags == 4
              && back.scenes[0].connections.size() == 1 && back.scenes[0].connections[0].method == "_on_clock_timeout",
              "the package keeps the scenes' signal connections (v16)");
        Runtime r;
        std::vector<ScriptDiagnostic> diagnostics;
        check(r.load_pack(bytes.data(), bytes.size(), error) && r.start(diagnostics), "connected scene starts from its package");
        simulate(r, 1);
        const auto log = runLog(r);
        check(count(log, "ready true") == 1, "editor connections are made before _ready()");
        check(count(log, "first") == 1, "a one-shot editor connection runs once");
        check(count(log, "part Part") == 1, "an instantiated scene brings its own connections");
        check(std::count_if(log.begin(), log.end(), [](const std::string& line){
                  return line.find("Timer.timeout -> Main._missing()") != std::string::npos && line.rfind("E ", 0) == 0;
              }) == 1, "a connection to a missing method is reported once, at the start");
        Description bad = d;
        bad.connections.push_back({5, 0, "timeout", "_on_timer_timeout", 0});
        check(!r.load(bad, error), "a connection to a node that is not there is refused");
    }
}

// Godot's Tween: steps, parallel tweeners, loops, transitions, callbacks and signals.
void tweenTests(){
    Description d;
    d.nodes.push_back(node(1, -1, NodeType::Node2D, "Main"));

    for(uint32_t i = 0; i < 4; ++i) d.nodes.push_back(node(2 + i, 0, NodeType::Node2D, std::array<const char*, 4>{"Box", "Fade", "Step", "Gone"}[i]));

    d.nodes[0].script = 0;
    d.scripts.push_back({"res://main.jet",
        "extends Node2D\nvar value := 0.0\nvar ticks := 0\nvar steps := []\nvar tween\n"
        "func _ready():\n"
        "\ttween = create_tween()\n"
        "\ttween.tween_property($Box, \"position\", Vector2(100, 0), 1.0)\n"
        "\ttween.tween_property($Box, \"position:y\", 50.0, 0.5).set_trans(Tween.TRANS_SINE).set_ease(Tween.EASE_OUT)\n"
        "\ttween.tween_callback(_on_done)\n"
        "\ttween.finished.connect(_on_finished)\n"
        "\ttween.step_finished.connect(func_step)\n"
        "\tvar fade = create_tween().set_parallel()\n"
        "\tfade.tween_property($Fade, \"alpha\", 0.0, 0.5)\n"
        "\tfade.tween_property($Fade, \"position:x\", 40.0, 0.5).set_delay(0.25)\n"
        "\tfade.chain().tween_callback(_on_fade)\n"
        "\tvar loop = create_tween().set_loops(3)\n"
        "\tloop.tween_property($Step, \"position:x\", 10.0, 0.1).as_relative()\n"
        "\tloop.tween_callback(_on_tick)\n"
        "\tcreate_tween().tween_method(_set_value, 0.0, 10.0, 1.0)\n"
        "\t$Gone.create_tween().tween_callback(_on_gone).set_delay(0.5)\n"
        "\t$Gone.queue_free()\n"
        "\tprint(\"trans \", Tween.TRANS_SINE, \" \", Tween.EASE_OUT, \" \", tween.is_valid(), \" \", tween.is_running())\n"
        "func func_step(idx):\n\tsteps.append(idx)\n"
        "func _on_done():\n\tprint(\"done \", $Box.position)\n"
        "func _on_finished():\n\tprint(\"finished \", steps, \" \", tween.is_valid(), \" \", value)\n\ttween.kill()\n"
        "func _on_fade():\n\tprint(\"fade \", $Fade.alpha, \" \", $Fade.position.x)\n"
        "func _on_tick():\n\tticks += 1\n\tprint(\"tick \", ticks, \" \", $Step.position.x)\n"
        "func _set_value(v):\n\tvalue = v\n"
        "func _on_gone():\n\tprint(\"gone\")\n", {}});
    Runtime r;
    check(startScene(r, d), "tween scene starts");
    simulate(r, 0.5f);
    check(std::abs(positionOf(r, 2).x - 50) < 2, "tween_property moves along its step (linear)");
    simulate(r, 1.3f);
    const auto log = runLog(r);
    auto has = [&](const std::string& text){ return std::find(log.begin(), log.end(), text) != log.end(); };
    check(has("trans 1 1 true true"), "Tween.TRANS_* and EASE_* constants; a new tween is valid and running");
    check(has("done (100.0, 50.0)") && std::abs(positionOf(r, 2).y - 50) < 0.01f, "steps run one after the other; \"position:y\" tweens one component");
    check(has("finished [0, 1, 2] false 10.0"), "step_finished for each step, then finished; a finished tween is no longer valid and kill() is fine; tween_method reached its end");
    check(has("fade 0.0 40.0"), "set_parallel() runs tweeners together, set_delay() waits, chain() starts a new step");
    check(has("tick 1 10.0") && has("tick 3 30.0") && !has("tick 4 40.0"), "set_loops(3) with as_relative() moves 10 more each loop");
    check(!has("gone"), "a node's tween dies with it");

    for(const auto& line : log) if(line.rfind("E ", 0) == 0) std::cerr << line << '\n';

    check(std::none_of(log.begin(), log.end(), [](const std::string& line){ return line.rfind("E ", 0) == 0; }), "no tween errors");

    //Godot's errors: appending to a started tween, a property the object does not have, a tween that is over.
    for(const char* body : {"\tvar t = create_tween()\n\tt.tween_interval(0.1)\n\tawait_frame = t\n",
                             "\tcreate_tween().tween_property(self, \"nope\", 1.0, 1.0)\n",
                             "\tvar t = create_tween()\n\tt.kill()\n\tt.tween_interval(1.0)\n"}){
        Description e;
        e.nodes.push_back(node(1, -1, NodeType::Node2D, "Main"));
        e.nodes[0].script = 0;
        e.scripts.push_back({"res://e.jet", std::string("extends Node2D\nvar await_frame\nvar frames := 0\nfunc _ready():\n") + body +
            "func _process(delta):\n\tframes += 1\n\tif frames == 3 and await_frame:\n\t\tawait_frame.tween_interval(1.0)\n", {}});
        Runtime x;
        check(startScene(x, e), "tween error scene starts");
        simulate(x, 0.1f);
        const auto errors = runLog(x);
        const bool reported = std::any_of(errors.begin(), errors.end(), [](const std::string& line){
            return line.find("Can not append to a Tween that has started") != std::string::npos
                || line.find("does not exist in Main") != std::string::npos || line.find("no longer valid") != std::string::npos;
        });

        check(reported, "tween misuse is reported as in Godot");
    }
}

// Godot's AnimationPlayer: value tracks (linear, nearest, one component), method tracks, loops, signals.
void animationPlayerTests(){
    using jetscript::Value;
    std::string error;
    auto key = [](float time, Value value, float transition = 1){
        AnimationKey k;
        k.time = time; k.value = std::move(value); k.transition = transition;
        return k;
    };

    auto call = [](float time, const char* method, std::vector<Value> args = {}){
        AnimationKey k;
        k.time = time; k.method = method; k.args = std::move(args);
        return k;
    };

    Description d;
    d.nodes.push_back(node(1, -1, NodeType::Node2D, "Main"));
    d.nodes.push_back(node(2, 0, NodeType::Node2D, "Box"));
    auto player = node(3, 0, NodeType::AnimationPlayer, "Player");
    Animation move;
    move.name = "move"; move.length = 1;
    AnimationTrack position; position.path = "Box"; position.property = "position";
    position.keys = {key(0, Value(jetscript::Vector2{0, 0})), key(1, Value(jetscript::Vector2{100, 50}))};
    AnimationTrack alpha; alpha.path = "Box"; alpha.property = "alpha"; alpha.interpolation = 0;
    alpha.keys = {key(0, Value(1.0)), key(0.5, Value(0.0))};
    AnimationTrack calls; calls.path = "."; calls.keys = {call(0.5, "_on_half", {Value(jetscript::Int(7))})};
    move.tracks = {position, alpha, calls};
    Animation spin;
    spin.name = "spin"; spin.length = 0.5; spin.loop = 1;
    AnimationTrack x; x.path = "Box"; x.property = "position:x"; x.keys = {key(0, Value(0.0)), key(0.5, Value(10.0))};
    AnimationTrack ticks; ticks.path = "."; ticks.keys = {call(0, "_on_spin")};
    spin.tracks = {x, ticks};
    player.extras().playerAnimations = {move, spin};
    player.extras().animation = "move";
    d.nodes.push_back(player);
    d.nodes[0].script = 0;
    d.scripts.push_back({"res://main.jet",
        "extends Node2D\nvar spins := 0\n"
        "func _ready():\n\t$Player.animation_finished.connect(_on_finished)\n"
        "\tprint(\"lists \", $Player.get_animation_list(), \" \", $Player.has_animation(\"spin\"), \" \", $Player.current_animation)\n"
        "func _on_half(v):\n\tprint(\"half \", v, \" \", $Box.alpha)\n"
        "func _on_finished(anim):\n\tprint(\"finished \", anim, \" \", $Box.position, \" \", $Player.is_playing())\n\t$Player.play(\"spin\")\n"
        "func _on_spin():\n\tspins += 1\n\tif spins == 3:\n\t\t$Player.stop()\n\t\tprint(\"stopped \", $Box.position.x, \" \", $Player.current_animation)\n"
        "\t\t$Player.play_backwards(\"move\")\n\t\t$Player.seek(0.25, true)\n"
        "\t\tprint(\"seek \", $Player.current_animation_position, \" \", $Box.position)\n", {}});

    const auto bytes = encode_pack(d, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[2].more().playerAnimations.size() == 2
          && back.nodes[2].more().playerAnimations[0].tracks[2].keys[0].method == "_on_half" && back.nodes[2].more().animation == "move",
          "the package keeps an AnimationPlayer's animations (v17)");

    Runtime r;
    std::vector<ScriptDiagnostic> diagnostics;
    check(r.load_pack(bytes.data(), bytes.size(), error) && r.start(diagnostics), "AnimationPlayer scene starts");
    simulate(r, 0.5f);
    check(std::abs(positionOf(r, 2).x - 50) < 2 && std::abs(positionOf(r, 2).y - 25) < 1, "a value track interpolates (autoplay)");
    simulate(r, 0.6f);
    simulate(r, 0.55f * 3);
    simulate(r, 0.05f);
    const auto log = runLog(r);
    auto has = [&](const std::string& text){ return std::find(log.begin(), log.end(), text) != log.end(); };
    check(has("lists [\"move\", \"spin\"] true move"), "get_animation_list(), has_animation(), current_animation");
    check(has("half 7 0.0"), "a method key calls with its arguments; nearest keys jump");
    check(has("finished move (100.0, 50.0) false"), "animation_finished at the end of a non-looping animation, values at its end");
    check(has("stopped 0.0 "), "a looping animation calls its first key each loop; stop() goes back to its start");
    check(has("seek 0.25 (25.0, 12.5)"), "play_backwards() and seek(time, true) update the pose");

    for(const auto& line : log) if(line.rfind("E ", 0) == 0) std::cerr << line << '\n';

    //the editor previews a pose without playing.
    Runtime editor;
    check(editor.load(d, error) && editor.preview_animation(3, "move", 0.5f) && std::abs(positionOf(editor, 2).x - 50) < 0.01f,
          "the editor previews an animation at a time");
    Description bad = d;
    bad.nodes[2].extras().playerAnimations[0].tracks[0].keys[1].time = 5;
    check(!editor.load(bad, error), "keys past the animation's length are refused");

    //crossfade: playback_default_blend_time, and play(name, custom_blend)
    Description fade;
    fade.nodes.push_back(node(1, -1, NodeType::Node2D, "Main"));
    fade.nodes.push_back(node(2, 0, NodeType::Node2D, "Box"));
    auto blender = node(3, 0, NodeType::AnimationPlayer, "Player");
    Animation left, right;
    left.name = "left"; left.loop = 1;
    right.name = "right"; right.loop = 1;
    AnimationTrack at0; at0.path = "Box"; at0.property = "position"; at0.keys = {key(0, Value(jetscript::Vector2{0, 0}))};
    AnimationTrack at100 = at0; at100.keys = {key(0, Value(jetscript::Vector2{100, 0}))};
    left.tracks = {at0};
    right.tracks = {at100};
    blender.extras().playerAnimations = {left, right};
    blender.extras().animation = "left";
    blender.extras().default_blend = 0.5f;
    fade.nodes.push_back(blender);
    fade.nodes[0].script = 0;
    fade.scripts.push_back({"res://fade.jet",
        "extends Node2D\nvar t := 0.0\n"
        "func _ready():\n\tprint(\"blend \", $Player.playback_default_blend_time)\n"
        "func _process(delta):\n\tt += delta\n"
        "\tif t >= 0.2 and t - delta < 0.2:\n\t\t$Player.play(\"right\")\n"
        "\tif t >= 1.0 and t - delta < 1.0:\n\t\t$Player.play(\"left\", 0.0)\n", {}});
    const auto fadeBytes = encode_pack(fade, error);
    Runtime faded;
    check(faded.load_pack(fadeBytes.data(), fadeBytes.size(), error) && faded.start(diagnostics), "a crossfade scene starts");
    simulate(faded, 0.45f);
    const float midway = positionOf(faded, 2).x;
    simulate(faded, 0.45f);
    const float arrived = positionOf(faded, 2).x;
    simulate(faded, 0.15f);
    check(midway > 35 && midway < 65 && std::abs(arrived - 100) < 0.01f, "play() fades from the old animation over the default blend time");
    check(std::abs(positionOf(faded, 2).x) < 0.01f, "play(name, 0) switches at once");
    const auto fadeLog = runLog(faded);
    check(std::find(fadeLog.begin(), fadeLog.end(), "blend 0.5") != fadeLog.end(), "playback_default_blend_time is read from the package");
}

// WorldEnvironment depth fog and GeometryInstance3D visibility range, seen through the scene camera (0, 2, 5).
void environmentTests(){
    std::string error;
    const Description base = scene();
    const auto plain = playScene(base);
    check(lit(plain) > 500, "the cube is drawn without fog or range");

    auto withFog = [&](float begin, float end){
        Description d = base;
        auto env = node(9, 0, NodeType::WorldEnvironment, "Env");
        env.extras().fog_enabled = true;
        env.extras().fog_begin = begin;
        env.extras().fog_end = end;
        d.nodes.push_back(env);
        return playScene(d);
    };

    //the cube is ~5 m away
    check(lit(withFog(1, 3)) == 0, "beyond fog_depth_end the geometry is gone");
    const auto foggy = withFog(2, 9);
    check(lit(foggy) > 0 && foggy != plain, "inside the fog band the geometry fades into the background");
    check(withFog(20, 40) == plain, "before fog_depth_begin nothing changes");

    auto withRange = [&](uint16_t begin, uint16_t beginMargin, uint16_t end, uint16_t endMargin, bool fade){
        Description d = base;
        auto& cube = d.nodes[3];
        cube.visibility_begin = begin; cube.visibility_begin_margin = beginMargin;
        cube.visibility_end = end; cube.visibility_end_margin = endMargin; cube.visibility_fade = fade;
        return playScene(d);
    };

    //cm, the cube centre is 522 cm away
    check(lit(withRange(0, 0, 300, 0, false)) == 0, "beyond visibility_range_end the node is not drawn");
    check(withRange(0, 0, 1000, 0, false) == plain, "within visibility_range_end it is");
    check(lit(withRange(1000, 0, 0, 0, false)) == 0, "closer than visibility_range_begin it is not drawn");
    const auto fading = withRange(0, 0, 400, 300, true);
    check(lit(fading) > 0 && fading != plain, "with fade Self it dissolves between end and end + margin");
    check(withRange(0, 0, 400, 300, false) == withRange(0, 0, 400, 0, false), "without fade the margins do not fade");

    //scripts, with Godot's names
    Description scripted = base;
    scripted.nodes[0].script = 0;
    scripted.scripts.push_back({"res://range.jet", "extends Node3D\nfunc _ready():\n"
        "\tvar cube: GeometryInstance3D = $Cube\n\tcube.visibility_range_end = 3.0\n"
        "\tcube.visibility_range_fade_mode = GeometryInstance3D.VISIBILITY_RANGE_FADE_SELF\n"
        "\tprint(cube.visibility_range_end, \" \", cube.visibility_range_fade_mode)\n", {}});
    check(lit(playScene(scripted)) == 0, "scripts set the visibility range");
    Description fogScript = base;
    auto env = node(9, 0, NodeType::WorldEnvironment, "Env");
    fogScript.nodes.push_back(env);
    fogScript.nodes[0].script = 0;
    fogScript.scripts.push_back({"res://fog.jet", "extends Node3D\nfunc _ready():\n"
        "\t$Env.fog_enabled = true\n\t$Env.fog_depth_begin = 1.0\n\t$Env.fog_depth_end = 3.0\n", {}});
    check(lit(playScene(fogScript)) == 0, "scripts turn the fog on");

    //the editor's Display Wireframe: edges only, then shaded again
    {
        Runtime r;
        r.load(base, error);
        r.set_editor_camera({0, 1.5f, 4}, {-0.3f, 0, 0}, 70);
        const auto shaded = frame(r);
        r.set_wireframe(true);
        const auto wires = frame(r);
        r.set_wireframe(false);
        check(lit(wires) > 50 && lit(wires) < lit(shaded) / 2 && frame(r) == shaded, "Display Wireframe draws the edges only");
    }

    //the package keeps them
    Description saved = base;
    saved.nodes[3].visibility_begin = 150; saved.nodes[3].visibility_end_margin = 65535; saved.nodes[3].visibility_fade = true;
    auto savedEnv = node(9, 0, NodeType::WorldEnvironment, "Env");
    savedEnv.extras().fog_enabled = true; savedEnv.extras().fog_begin = 12.5f; savedEnv.extras().fog_end = 80;
    saved.nodes.push_back(savedEnv);
    const auto bytes = encode_pack(saved, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[3].visibility_begin == 150
          && back.nodes[3].visibility_end_margin == 65535 && back.nodes[3].visibility_fade && back.nodes[4].more().fog_enabled
          && back.nodes[4].more().fog_begin == 12.5f && back.nodes[4].more().fog_end == 80, "the package keeps fog and visibility range");
    Description badFog = saved;
    badFog.nodes[4].extras().fog_end = 5;
    Runtime r;
    check(!r.load(badFog, error), "fog_depth_end must be beyond fog_depth_begin");
}

// Palette cycling: the palette is sorted from dark to light and shifts while the game runs, in 3D materials and 2D nodes.
void paletteTests(){
    std::string error;
    //a horizontal gradient of 32 greys
    std::vector<uint8_t> gradient(32 * 8 * 4);

    for(int y = 0; y < 8; ++y)
        for(int x = 0; x < 32; ++x){
            uint8_t* p = &gradient[size_t(y * 32 + x) * 4];
            p[0] = p[1] = p[2] = uint8_t(x * 8);
            p[3] = 255;
        }

    TextureAsset cycling;
    check(makeTexture("res://lava.png", 32, 8, gradient.data(), cycling, error, PaletteMode::Auto, 10) && cycling.palette_fps == 10
          && cycling.palette.size() == 32, "a cycling texture gets a palette");
    bool sorted = true;

    for(size_t i = 1; i < cycling.palette.size(); ++i) sorted = sorted && (cycling.palette[i] >> 11) >= (cycling.palette[i - 1] >> 11);

    check(sorted, "its palette goes from dark to light");
    TextureAsset refused;
    check(!makeTexture("res://holes.png", 16, 16, checker(16, 16, 2, true).data(), refused, error, PaletteMode::Auto, 10),
          "palette cycling refuses transparent pixels");
    check(!makeTexture("res://rgb.png", 32, 8, gradient.data(), refused, error, PaletteMode::Rgb565, 10), "and the RGB565 mode");
    TextureAsset many;
    check(makeTexture("res://many.png", 128, 128, checker(128, 128, 0, false).data(), many, error, PaletteMode::Auto, 5)
          && !many.palette.empty() && many.palette.size() <= 256, "Auto quantizes a cycling image with more than 256 colours");

    //3D: an unlit cube with the gradient
    Description d = scene();
    d.nodes[3].texture = 0;
    d.nodes[3].shading = Shading::Unlit;
    d.nodes[3].color = 0xffffff;
    Description still = d;
    d.textures.push_back(cycling);
    TextureAsset plain;
    makeTexture("res://lava.png", 32, 8, gradient.data(), plain, error);
    still.textures.push_back(plain);
    check(playScene(still, 0) == playScene(still, 0.5f), "a still texture does not change");
    check(playScene(d, 0) != playScene(d, 0.5f), "a cycling texture changes while the game runs");
    const auto bytes = encode_pack(d, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.textures[0].palette_fps == 10
          && back.textures[0].palette == cycling.palette, "the package keeps the cycling speed");

    //2D: a Sprite2D with the same texture
    Description flat;
    flat.nodes.push_back(node(1, -1, NodeType::Node2D, "World"));
    auto sprite = node(2, 0, NodeType::Sprite2D, "Lava");
    sprite.texture = 0; sprite.color = 0xffffff; sprite.position = {100, 80, 0}; sprite.scale = {4, 4, 1};
    flat.nodes.push_back(sprite);
    flat.textures.push_back(cycling);
    check(playScene(flat, 0) != playScene(flat, 0.5f), "a Sprite2D's palette cycles too");
}

// Jet's lens flare as overlay items: shown when the light's direction is in view, faded at the screen edges.
void flareTests(){
    std::string error;
    //camera at the origin looking along -z, nothing else in the way
    auto sky = [](float yaw, float pitch, bool flare){
        Description d;
        d.nodes.push_back(node(1, -1, NodeType::Node3D, "World"));
        auto camera = node(2, 0, NodeType::Camera3D, "Camera3D");
        camera.extras().current = true;
        d.nodes.push_back(camera);
        //a light shines along its -z, so with yaw 180 its direction points at the camera's view
        auto sun = node(3, 0, NodeType::DirectionalLight3D, "Sun");
        sun.rotation = {pitch, yaw, 0};
        sun.extras().lens_flare = flare;
        d.nodes.push_back(sun);
        return d;
    };

    auto flareItems = [&](const Description& d, int* alpha = nullptr){
        Runtime r;
        std::vector<ScriptDiagnostic> diagnostics;

        if(!r.load(d, error) || !r.start(diagnostics)) return -1;

        r.update(0);
        r.render();
        int count = 0;

        for(const auto& it : r.overlay())
            if(it.type == NodeType::DirectionalLight3D){
                ++count;

                if(alpha) *alpha = std::max(*alpha, int(it.alpha));
            }

        return count;
    };

    int ahead = 0, edge = 0;
    check(flareItems(sky(180, 0, true), &ahead) > 3, "the flare shows when the sun is in view");
    check(flareItems(sky(180, 0, false)) == 0, "only with lens_flare on");
    check(flareItems(sky(0, 0, true)) == 0, "a sun behind the camera has no flare");
    //43 degrees off the view axis: ~14 px from the left edge of a 75 degree 4:3 view
    check(flareItems(sky(223, 0, true), &edge) > 0 && edge > 0 && edge < ahead, "the flare fades towards the screen edge");
    const auto plain = playScene(sky(180, 0, false)), flared = playScene(sky(180, 0, true));
    const size_t centre = size_t(Height / 2) * Width + Width / 2;
    check((flared[centre] >> 11) > (plain[centre] >> 11), "it brightens the image around the sun");

    Description scripted = sky(180, 0, false);
    scripted.nodes[0].script = 0;
    scripted.scripts.push_back({"res://flare.jet", "extends Node3D\nfunc _ready():\n\t$Sun.lens_flare = true\n", {}});
    check(playScene(scripted) == flared, "scripts turn the flare on");

    //a box between the camera and the sun hides it; see-through and Background geometry do not
    auto blocked = [&](auto change){
        Description d = sky(180, 0, true);
        auto box = node(4, 0, NodeType::MeshInstance3D, "Block");
        box.position = {0, 0, -3};
        change(box);
        d.nodes.push_back(box);
        return flareItems(d);
    };
    check(blocked([](NodeDesc&){}) == 0, "an opaque mesh in front of the sun hides the flare");
    check(blocked([](NodeDesc& b){ b.position = {2, 0, -3}; }) > 3, "a mesh beside the line to the sun does not");
    check(blocked([](NodeDesc& b){ b.alpha = 0.5f; }) > 3 && blocked([](NodeDesc& b){ b.shading = Shading::Additive; }) > 3
          && blocked([](NodeDesc& b){ b.draw_order = DrawOrder::Background; }) > 3, "see-through and Background meshes do not");
    //while playing it fades out as Jet's does, at 4 per second
    {
        Description d = sky(180, 0, true);
        auto box = node(4, 0, NodeType::MeshInstance3D, "Block");
        box.position = {0, 0, -3}; box.visible = false;
        d.nodes.push_back(box);
        d.nodes[0].script = 0;
        d.scripts.push_back({"res://show.jet", "extends Node3D\nvar frames := 0\nfunc _process(delta):\n\tframes += 1\n"
                             "\tif frames == 2:\n\t\t$Block.visible = true\n", {}});
        Runtime r;
        std::vector<ScriptDiagnostic> diagnostics;
        check(r.load(d, error) && r.start(diagnostics), "the fading flare scene starts");
        auto strongest = [&]{
            r.update(0.05f);
            r.render();
            int alpha = 0;

            for(const auto& it : r.overlay()) if(it.type == NodeType::DirectionalLight3D) alpha = std::max(alpha, int(it.alpha));

            return alpha;
        };
        const int before = strongest(), fading = strongest();
        int later = fading;

        for(int i = 0; i < 8; ++i) later = strongest();

        check(before > 0 && fading > 0 && fading < before && later == 0, "the flare fades out behind geometry");
    }
    const auto bytes = encode_pack(sky(180, 0, true), error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[2].more().lens_flare, "the package keeps lens_flare");
}

// Jet's PostFX passes, switched per scene by the WorldEnvironment (all compiled in on the PC).
void postfxTests(){
    std::string error;
    const Description base = scene();
    const auto plain = playScene(base);

    auto with = [&](auto set){
        Description d = base;
        auto env = node(9, 0, NodeType::WorldEnvironment, "Env");
        set(env.extras());
        d.nodes.push_back(env);
        return playScene(d);
    };

    check(with([](NodeExtras&){}) == plain, "a WorldEnvironment without effects changes nothing");
    const auto crt = with([](NodeExtras& e){ e.crt = true; e.crt_intensity = 128; });
    check(crt != plain && crt[size_t(1) * Width + 2] < plain[size_t(1) * Width + 2] && crt[2] == plain[2], "CRT darkens every other row");
    check(with([](NodeExtras& e){ e.cel_shading = true; e.cel_bits = 6; }) != plain, "cel shading bands the lighting");
    check(with([](NodeExtras& e){ e.fxaa = true; }) != plain, "FXAA smooths the edges");
    //bloom only spreads bright pixels: a white unlit cube
    {
        Description bright = base;
        bright.nodes[3].shading = Shading::Unlit;
        bright.nodes[3].color = 0xffffff;
        const auto white = playScene(bright);
        auto env = node(9, 0, NodeType::WorldEnvironment, "Env");
        env.extras().bloom = true;
        bright.nodes.push_back(env);
        check(playScene(bright) != white, "bloom makes bright areas glow");
    }
    check(with([](NodeExtras& e){ e.pixelate = true; }) != plain, "pixelate makes big pixels");
    check(with([](NodeExtras& e){ e.chromatic = true; }) != plain, "chromatic aberration shifts the channels");
    check(with([](NodeExtras& e){ e.motion_blur = true; }) != plain, "motion blur mixes in the previous frame");

    Description scripted = base;
    scripted.nodes.push_back(node(9, 0, NodeType::WorldEnvironment, "Env"));
    scripted.nodes[0].script = 0;
    scripted.scripts.push_back({"res://crt.jet", "extends Node3D\nfunc _ready():\n\t$Env.crt_scanlines = true\n\t$Env.crt_intensity = 128.0 / 255.0\n"
        "\t$Env.cel_shading_bands = 4\n\tprint($Env.cel_shading_bands)\n", {}});
    check(playScene(scripted) == crt, "scripts switch the effects");

    Description saved = base;
    auto env = node(9, 0, NodeType::WorldEnvironment, "Env");
    env.extras().crt = true; env.extras().motion_blur = true; env.extras().crt_intensity = 77; env.extras().cel_bits = 3;
    saved.nodes.push_back(env);
    const auto bytes = encode_pack(saved, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[4].more().crt && back.nodes[4].more().motion_blur
          && !back.nodes[4].more().bloom && back.nodes[4].more().crt_intensity == 77 && back.nodes[4].more().cel_bits == 3,
          "the package keeps the post-processing");
}

void specularTests(){
    //specular is a Phong highlight (and the water's ripples) only, as the Inspector shows it
    auto shaded = [](Shading shading, float specular){
        Description d = scene();
        d.nodes[3].shading = shading; d.nodes[3].specular = specular;
        return playScene(d);
    };
    check(shaded(Shading::Gouraud, 0.5f) == shaded(Shading::Gouraud, 0) && shaded(Shading::Flat, 0.9f) == shaded(Shading::Flat, 0),
          "Gouraud and Flat ignore specular (Jet keeps its fast lighting)");
}

void canvasTests(){
    std::string error;
    std::vector<ScriptDiagnostic> diagnostics;
    //2D blend modes: a ColorRect over a mid grey background
    Description base;
    base.nodes.push_back(node(1, -1, NodeType::Node3D, "World"));
    auto env = node(2, 0, NodeType::WorldEnvironment, "Env");
    env.extras().background = 0x808080;
    base.nodes.push_back(env);
    auto rect = node(3, 0, NodeType::ColorRect, "Rect");
    rect.position = {10, 10, 0}; rect.extras().size = {40, 40, 0};
    base.nodes.push_back(rect);
    auto tinted = [&](CanvasBlend mode, uint32_t color){
        Description d = base;
        d.nodes[2].blend_mode = mode; d.nodes[2].color = color;
        return playScene(d);
    };
    const size_t inside = size_t(30) * Width + 30;
    check(tinted(CanvasBlend::Add, 0x404040)[inside] == rgb565(0xc0c0c0), "blend_mode Add adds to what is behind");
    check(tinted(CanvasBlend::Subtract, 0x202020)[inside] == rgb565(0x606060), "blend_mode Subtract takes it away");
    check(tinted(CanvasBlend::Multiply, 0xff0000)[inside] == rgb565(0x800000), "blend_mode Multiply tints it");
    check(tinted(CanvasBlend::Mix, 0x202020)[inside] == rgb565(0x202020), "Mix draws over it");

    Description scripted = base;
    scripted.nodes[2].color = 0x404040;
    scripted.nodes[0].script = 0;
    scripted.scripts.push_back({"res://add.jet", "extends Node3D\nfunc _ready():\n\t$Rect.blend_mode = CanvasItemMaterial.BLEND_MODE_ADD\n", {}});
    check(playScene(scripted) == tinted(CanvasBlend::Add, 0x404040), "scripts set blend_mode with Godot's constants");

    //mirroring: frame 0 of the sheet is red then green, twice as wide with the flipped copy
    const uint32_t red = 0xff0000ff, green = 0xff00ff00, blue = 0xffff0000;
    const std::vector<uint32_t> rgba = {red, green, blue, blue, red, green, blue, blue};
    TextureAsset sheet;
    check(makeTexture("res://sheet.png", 4, 2, reinterpret_cast<const uint8_t*>(rgba.data()), sheet, error), "mirror sheet converts");
    Description sprites;
    sprites.nodes.push_back(node(1, -1, NodeType::Node2D, "World"));
    auto ship = node(2, 0, NodeType::Sprite2D, "Ship");
    ship.texture = 0; ship.hframes = 2; ship.color = 0xffffff; ship.position = {100, 80, 0}; ship.scale = {10, 10, 1}; ship.mirror_h = true;
    sprites.nodes.push_back(ship);
    sprites.textures.push_back(sheet);
    Runtime r;
    check(r.load(sprites, error), "a mirrored sprite loads");
    r.render();
    auto at = [&](int x, int y){ return r.pixels()[size_t(y) * size_t(r.width()) + size_t(x)]; };
    const uint16_t r565 = rgb565(0xff0000), g565 = rgb565(0x00ff00);
    check(at(85, 80) == r565 && at(95, 80) == g565 && at(105, 80) == g565 && at(115, 80) == r565 && at(125, 80) != r565,
          "Mirror H appends a flipped copy of the frame");

    //Camera3D.unproject_position: fov 90 at z = 5, so 1 m beside the origin is 120 / 5 px from the centre
    Description view;
    view.nodes.push_back(node(1, -1, NodeType::Node3D, "World"));
    auto camera = node(2, 0, NodeType::Camera3D, "Cam");
    camera.position = {0, 0, 5}; camera.extras().current = true; camera.extras().fov = 90;
    view.nodes.push_back(camera);
    view.nodes[0].script = 0;
    view.scripts.push_back({"res://project.jet", "extends Node3D\nfunc _ready():\n\tvar p = $Cam.unproject_position(Vector3(1, 1, 0))\n"
        "\tprint(\"at \", round(p.x), \" \", round(p.y))\n\tprint(\"behind \", $Cam.is_position_behind(Vector3(0, 0, 9)), \" \", "
        "$Cam.is_position_behind(Vector3(0, 0, 0)))\n", {}});
    Runtime projector;
    check(projector.load(view, error) && projector.start(diagnostics), "the unproject scene starts");
    check(hasLog(projector, "at 184.0 96.0", false), "unproject_position gives the screen pixel");
    Runtime behind;
    behind.load(view, error);
    behind.start(diagnostics);
    check(hasLog(behind, "behind true false", false), "is_position_behind");

    //MeshInstance3D.shading from scripts
    Description lit = scene();
    lit.nodes[0].script = 0;
    lit.scripts.push_back({"res://unlit.jet", "extends Node3D\nfunc _ready():\n\t$Cube.shading = MeshInstance3D.SHADING_UNLIT\n", {}});
    Description unlit = scene();
    unlit.nodes[3].shading = Shading::Unlit;
    check(playScene(lit) == playScene(unlit), "scripts change the shading");

    //the package keeps them
    Description saved = sprites;
    saved.nodes[1].mirror_v = true; saved.nodes[1].blend_mode = CanvasBlend::Multiply;
    saved.nodes.push_back(node(3, 0, NodeType::MeshInstance3D, "Lake"));
    saved.nodes[2].black_border = true; saved.nodes[2].water_far_edge = true;
    const auto bytes = encode_pack(saved, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[1].mirror_h && back.nodes[1].mirror_v
          && back.nodes[1].blend_mode == CanvasBlend::Multiply && back.nodes[2].black_border && back.nodes[2].water_far_edge
          && bytes[4] == 23, "the package keeps blend modes, mirroring, Outside UV and Mirror at Far Edge");
}

void waterTests(){
    //a lake below a level camera, a red block standing on its far shore, a gradient sky
    Description lake;
    lake.nodes.push_back(node(1, -1, NodeType::Node3D, "World"));
    auto camera = node(2, 0, NodeType::Camera3D, "Camera3D");
    camera.position = {0, 1, 6}; camera.extras().current = true;
    lake.nodes.push_back(camera);
    auto water = node(3, 0, NodeType::MeshInstance3D, "Water");
    water.shape = Shape::Plane; water.shading = Shading::Water; water.alpha = 0.7f; water.color = 0x103050; water.scale = {4, 1, 4};
    lake.nodes.push_back(water);
    auto block = node(4, 0, NodeType::MeshInstance3D, "Block");
    block.position = {0, 1, -4.5f}; block.scale = {2, 2, 1}; block.shading = Shading::Unlit; block.color = 0xff0000;
    lake.nodes.push_back(block);
    auto env = node(5, 0, NodeType::WorldEnvironment, "Env");
    env.extras().background_mode = Background::Gradient;
    lake.nodes.push_back(env);
    {
        Description floor = scene();
        floor.nodes[3].shape = Shape::Plane; floor.nodes[3].scale = {4, 1, 4}; floor.nodes[3].shading = Shading::Unlit; floor.nodes[3].color = 0xffffff;
        const auto above = playScene(floor);
        check(std::count(above.begin(), above.end(), rgb565(0xffffff)) > 10000, "a Plane faces up, like Godot's PlaneMesh (back-face culling keeps it)");
    }
    Description shore = lake;
    shore.nodes[2].water_far_edge = true;
    const auto horizon = playScene(lake), edge = playScene(shore);
    check(horizon != edge, "Mirror at Far Edge moves the reflections");
    //the block's reflection reaches down below the shore, its height (the horizon mirrors sky there)
    auto redRows = [](const std::vector<uint16_t>& image, int first, int last){
        size_t red = 0;

        for(int y = first; y < last; ++y)
            for(int x = 140; x < 180; ++x) red += image[size_t(y) * Width + size_t(x)] >> 11;

        return red;
    };
    check(redRows(edge, Height / 2 + 25, Height / 2 + 50) > 2 * redRows(horizon, Height / 2 + 25, Height / 2 + 50) + 100,
          "reflections mirror around the far shore");

    //Mirror at Point: a sea reaching the horizon, mirrored at the block (an island's centre)
    Description sea = lake;
    sea.nodes[2].scale = {60, 1, 60};
    sea.nodes[2].extras().subdivide[0] = sea.nodes[2].extras().subdivide[1] = 5;
    const auto open = playScene(sea);
    sea.nodes[2].extras().water_at_point = true;
    sea.nodes[2].extras().water_point = {0, 0, -4.5f};
    const auto anchored = playScene(sea);
    check(redRows(anchored, Height / 2 + 25, Height / 2 + 50) > 2 * redRows(open, Height / 2 + 25, Height / 2 + 50) + 100,
          "Mirror at Point mirrors around the point on the water");
    Description moved = sea;
    moved.nodes[2].extras().water_point = {};
    moved.nodes[0].script = 0;
    moved.scripts.push_back({"res://shore.jet", "extends Node3D\nfunc _process(delta):\n\t$Water.water_mirror_point = Vector3(0, 0, -4.5)\n", {}});
    check(playScene(moved) == anchored, "scripts move the mirror point");

    //Godot's PlaneMesh subdivisions: (w + 1) x (d + 1) quads
    auto planeTriangles = [&](int width, int depth){
        Description d = scene();
        d.nodes[3].shape = Shape::Plane; d.nodes[3].scale = {2, 1, 2};
        d.nodes[3].extras().subdivide[0] = uint8_t(width); d.nodes[3].extras().subdivide[1] = uint8_t(depth);
        Runtime r;
        std::string error;

        if(!r.load(d, error)) return -1;

        r.set_editor_camera({0, 3, 3}, {-0.8f, 0, 0}, 70);
        r.render();
        return r.triangles();
    };
    check(planeTriangles(0, 0) == 2 && planeTriangles(3, 1) == 16, "Plane subdivide_width and subdivide_depth make a grid");

    Description saved = sea;
    std::string error;
    const auto bytes = encode_pack(saved, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[2].more().water_at_point && back.nodes[2].more().water_point.z == -4.5f
          && back.nodes[2].more().subdivide[0] == 5 && !back.nodes[3].hasExtras(), "the package keeps the subdivisions and the mirror point");
}

void lodTests(){
    std::string error;
    //a finely tessellated sphere, as an imported model
    MeshAsset ball;
    ball.path = "res://ball.obj#Ball";
    const int rings = 32, sides = 48;

    for(int r = 0; r <= rings; ++r)
        for(int s = 0; s <= sides; ++s){
            const float a = Pi * r / rings, b = 2 * Pi * s / sides;
            const Vec3 p{std::sin(a) * std::cos(b), std::cos(a), std::sin(a) * std::sin(b)};
            ball.vertices.push_back({p * 0.5f, p, float(s) / sides, float(r) / rings});
        }

    for(int r = 0; r < rings; ++r)
        for(int s = 0; s < sides; ++s){
            const uint16_t a = uint16_t(r * (sides + 1) + s), b = uint16_t(a + sides + 1);
            ball.indices.insert(ball.indices.end(), {a, uint16_t(a + 1), b, uint16_t(a + 1), uint16_t(b + 1), b});
        }

    {
        MeshAsset smaller = ball;
        reduceMesh(smaller, 25);
        bool inside = !smaller.indices.empty();

        for(uint16_t i : smaller.indices) inside = inside && i < smaller.vertices.size();

        check(inside && smaller.indices.size() <= ball.indices.size() * 30 / 100 && smaller.indices.size() >= ball.indices.size() * 15 / 100
              && smaller.vertices.size() < ball.vertices.size() / 2, "Keep Triangles 25% keeps about a quarter of the triangles");
    }

    generateLods(ball);
    check(ball.lods.size() >= 2 && ball.lods[0].indices.size() < ball.indices.size() && ball.lods[1].indices.size() < ball.lods[0].indices.size()
          && ball.lods[0].error <= ball.lods[1].error, "Generate LODs makes coarser levels with a growing error");

    Description d = scene();
    d.meshes.push_back(ball);
    d.nodes[3].shape = Shape::Mesh; d.nodes[3].mesh = 0;
    //the ball at the origin, the camera `distance` metres away
    auto triangles = [&](float distance, float bias){
        Description v = d;
        v.nodes[3].position = {0, 0.5f, 0};
        v.nodes[3].lod_bias = uint8_t(bias * 10);
        Runtime r;

        if(!r.load(v, error)) return -1;

        r.set_editor_camera({0, 0.5f, distance}, {0, 0, 0}, 70);
        r.render();
        return r.triangles();
    };
    const int full = triangles(5, 25.5f), coarse = triangles(5, 1), closer = triangles(1.2f, 1);
    check(full > 0 && coarse > 0 && coarse < full / 3, "a small model draws a simpler LOD when the change is under a pixel");
    check(closer > coarse, "closer, it switches back to a more detailed LOD");

    Description saved = d;
    saved.nodes[3].lod_bias = 37;
    const auto bytes = encode_pack(saved, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.meshes[0].lods.size() == ball.lods.size()
          && back.meshes[0].lods.back().indices == ball.lods.back().indices && back.meshes[0].lods[0].error == ball.lods[0].error
          && back.nodes[3].lod_bias == 37, "the package keeps the LODs and lod_bias");
}

// A two-bone arm as a .glb: the tip bends 90 degrees around Z over one second ("Bend").
std::vector<uint8_t> armGlb(){
    std::vector<uint8_t> bin;
    auto floats = [&](std::initializer_list<float> values){
        for(float v : values){ uint8_t b[4]; std::memcpy(b, &v, 4); bin.insert(bin.end(), b, b + 4); }
    };
    floats({-0.2f, 0, 0, 0.2f, 0, 0, 0, 0.5f, 0, -0.2f, 1, 0, 0.2f, 1, 0, 0, 1.5f, 0});
    for(int v = 0; v < 6; ++v) bin.insert(bin.end(), {uint8_t(v < 3 ? 0 : 1), 0, 0, 0});
    for(int v = 0; v < 6; ++v) floats({1, 0, 0, 0});
    floats({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
    floats({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 1});
    floats({0, 1});
    floats({0, 0, 0, 1, 0, 0, std::sin(Pi / 4), std::cos(Pi / 4)});
    std::string json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],)"
        R"("nodes":[{"name":"Body","mesh":0,"skin":0},{"name":"Root","children":[2]},{"name":"Tip","translation":[0,1,0]}],)"
        R"("meshes":[{"name":"Arm","primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2}}]}],)"
        R"("skins":[{"joints":[1,2],"inverseBindMatrices":3}],)"
        R"("animations":[{"name":"Bend","channels":[{"sampler":0,"target":{"node":2,"path":"rotation"}}],"samplers":[{"input":4,"output":5}]}],)"
        R"("buffers":[{"byteLength":360}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":72},{"buffer":0,"byteOffset":72,"byteLength":24},)"
        R"({"buffer":0,"byteOffset":96,"byteLength":96},{"buffer":0,"byteOffset":192,"byteLength":128},{"buffer":0,"byteOffset":320,"byteLength":8},)"
        R"({"buffer":0,"byteOffset":328,"byteLength":32}],"accessors":[{"bufferView":0,"componentType":5126,"count":6,"type":"VEC3"},)"
        R"({"bufferView":1,"componentType":5121,"count":6,"type":"VEC4"},{"bufferView":2,"componentType":5126,"count":6,"type":"VEC4"},)"
        R"({"bufferView":3,"componentType":5126,"count":2,"type":"MAT4"},{"bufferView":4,"componentType":5126,"count":2,"type":"SCALAR"},)"
        R"({"bufferView":5,"componentType":5126,"count":2,"type":"VEC4"}]})";

    while(json.size() % 4) json += ' ';

    std::vector<uint8_t> glb{'g', 'l', 'T', 'F'};
    auto u32 = [&](uint32_t v){ for(int i = 0; i < 4; ++i) glb.push_back(uint8_t(v >> (8 * i))); };
    u32(2); u32(uint32_t(12 + 8 + json.size() + 8 + bin.size()));
    u32(uint32_t(json.size())); u32(0x4E4F534A); glb.insert(glb.end(), json.begin(), json.end());
    u32(uint32_t(bin.size())); u32(0x004E4942); glb.insert(glb.end(), bin.begin(), bin.end());
    return glb;
}

void gltfTests(){
    std::string error;
    GltfModel model;
    GltfImportOptions options;
    options.generate_lods = false;
    check(importGltf(armGlb(), nullptr, options, model, error) && model.parts.size() == 2 && model.skeletons.size() == 1
          && model.skeletons[0].bones.size() == 2 && model.skeletons[0].clips.size() == 1 && model.skeletons[0].clips[0].name == "Bend"
          && model.skeletons[0].bones[1].parent == 0, "a skinned glTF imports as a skeleton, its clip and one part per bone");
    const GltfPart& tip = model.parts[1];
    check(tip.bone == 1 && tip.mesh.vertices.size() == 3 && std::abs(tip.mesh.vertices[2].position.y - 0.5f) < 1e-4f,
          "rigid skinning: a part's vertices are in its bone's space");
    check(!importGltf({'{', '}'}, nullptr, options, model, error), "a file that is not glTF 2.0 is refused");

    //the scene the editor makes of it: Skeleton3D > BoneAttachment3D > MeshInstance3D, and a player with its library
    importGltf(armGlb(), nullptr, options, model, error);
    Description d = scene();
    for(auto& part : model.parts){ part.mesh.path = "res://arm.glb#" + part.name; d.meshes.push_back(part.mesh); }
    model.skeletons[0].path = "res://arm.glb#skin0";
    d.skeletons.push_back(model.skeletons[0]);
    auto skeleton = node(10, 0, NodeType::Skeleton3D, "Skeleton3D");
    skeleton.extras().skeleton = 0;
    d.nodes.push_back(skeleton);
    const int skeletonIndex = int(d.nodes.size()) - 1;
    for(int b = 0; b < 2; ++b){
        auto attachment = node(uint32_t(11 + b * 2), skeletonIndex, NodeType::BoneAttachment3D, b ? "Tip" : "Root");
        attachment.extras().bone_name = b ? "Tip" : "Root";
        if(b) attachment.position = {0, 1, 0};
        d.nodes.push_back(attachment);
        auto mesh = node(uint32_t(12 + b * 2), int(d.nodes.size()) - 1, NodeType::MeshInstance3D, "Part");
        mesh.shape = Shape::Mesh; mesh.mesh = b;
        d.nodes.push_back(mesh);
    }
    auto player = node(20, 0, NodeType::AnimationPlayer, "AnimationPlayer");
    player.extras().library = "res://arm.glb#skin0";
    player.extras().animation = "Bend";
    d.nodes.push_back(player);
    d.nodes[0].script = 0;
    d.scripts.push_back({"res://watch.jet", "extends Node3D\nvar t := 0.0\nfunc _process(delta):\n\tt += delta\n"
        "\tif t > 0.45 and t < 0.55:\n\t\tprint(\"tip \", round($Skeleton3D/Tip.rotation_degrees.z), \" \", round($Skeleton3D/Tip.global_position.y))\n"
        "\t\tprint(\"clips \", $AnimationPlayer.get_animation_list())\n", {}});
    Runtime r;
    std::vector<ScriptDiagnostic> diagnostics;
    check(r.load(d, error) && r.start(diagnostics), "a scene with a skeleton loads");
    if(!error.empty()) std::cerr << error << "\n";
    for(int i = 0; i < 30; ++i) r.update(1.0f / 60);
    const auto log = r.take_log();
    bool bent = false, listed = false;

    //halfway through, a frame or two behind _process
    for(const auto& line : log){
        float angle = 0, height = 0;

        if(std::sscanf(line.text.c_str(), "tip %f %f", &angle, &height) == 2) bent = bent || (angle > 35 && angle <= 46 && height == 1);

        listed = listed || line.text.find("Bend") != std::string::npos;
    }

    check(bent, "the imported clip bends the tip bone (about 45 degrees halfway)");
    check(listed, "the player lists the imported clips");

    const auto bytes = encode_pack(d, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.skeletons.size() == 1 && back.skeletons[0].clips[0].channels.size() == 1
          && back.skeletons[0].bones[1].name == "Tip" && back.nodes[size_t(skeletonIndex) + 3].more().bone_name == "Tip"
          && back.nodes.back().more().library == "res://arm.glb#skin0" && bytes[4] == 23, "the package (v22) keeps skeletons, clips and bone names");

    //the editor sets each imported clip's loop; then a crossfade between two clips of the skeleton
    SkeletalClip rest, hold;
    rest.name = "Rest"; rest.length = 1;
    rest.channels.push_back({1, 1, false, {0}, {0, 0, 0, 1}});
    hold.name = "Hold"; hold.length = 1;
    hold.channels.push_back({1, 1, false, {0}, {0, 0, std::sin(Pi / 4), std::cos(Pi / 4)}});
    d.skeletons[0].clips.push_back(rest);
    d.skeletons[0].clips.push_back(hold);
    Animation once;
    once.name = "Bend"; once.length = 1; once.loop = 0; once.skeleton = 0; once.clip = 0;
    d.nodes.back().extras().playerAnimations = {once};
    d.scripts[0].source = "extends Node3D\nvar t := 0.0\nfunc _process(delta):\n\tt += delta\n"
        "\tif t >= 1.2 and t - delta < 1.2:\n"
        "\t\tprint(\"ended \", $AnimationPlayer.is_playing(), \" \", round($Skeleton3D/Tip.rotation_degrees.z))\n\t\t$AnimationPlayer.play(\"Rest\")\n"
        "\tif t >= 1.5 and t - delta < 1.5:\n\t\t$AnimationPlayer.play(\"Hold\", 0.4)\n"
        "\tif t >= 1.7 and t - delta < 1.7:\n\t\tprint(\"fading \", round($Skeleton3D/Tip.rotation_degrees.z))\n"
        "\tif t >= 2.0 and t - delta < 2.0:\n\t\tprint(\"held \", round($Skeleton3D/Tip.rotation_degrees.z))\n";
    const auto clipBytes = encode_pack(d, error);
    check(decode_pack(clipBytes.data(), clipBytes.size(), back, error) && back.nodes.back().more().playerAnimations.size() == 1
          && back.nodes.back().more().playerAnimations[0].clip == 0 && back.nodes.back().more().playerAnimations[0].loop == 0,
          "the package keeps an imported clip's loop");
    Runtime clips;
    check(clips.load_pack(clipBytes.data(), clipBytes.size(), error) && clips.start(diagnostics), "a scene with three clips loads");
    simulate(clips, 2.1f);
    bool ended = false, fading = false, held = false;

    for(const auto& line : runLog(clips)){
        float angle = 0;
        ended = ended || line == "ended false 90.0";
        fading = fading || (std::sscanf(line.c_str(), "fading %f", &angle) == 1 && angle > 35 && angle < 60);
        held = held || line == "held 90.0";
    }

    check(ended, "an imported clip without loop stops at its end");
    check(fading && held, "play(name, blend) crossfades the bones between clips");
    //the Animation panel's preview poses the bones without playing
    Runtime editor;
    NodeDesc tipPose;
    check(editor.load(d, error) && editor.preview_animation(20, "Hold", 0.5f) && editor.node_state(13, tipPose) && std::abs(tipPose.rotation.z - 90) < 0.5f,
          "the editor previews an imported clip");
    Description wrong = d;
    wrong.nodes.back().extras().playerAnimations[0].clip = 7;
    check(!clips.load(wrong, error), "an imported clip that is not in its skeleton is refused");
}

void blendTests(){
    std::string error;
    Description base = scene();
    auto env = node(9, 0, NodeType::WorldEnvironment, "Env");
    env.extras().background = 0x808080;
    base.nodes.push_back(env);
    const size_t center = size_t(Height / 2) * Width + Width / 2;

    auto shade = [&](Shading shading, uint32_t color, float alpha){
        Description d = base;
        d.nodes[3].shading = shading; d.nodes[3].color = color; d.nodes[3].alpha = alpha;
        return playScene(d)[center];
    };

    check(shade(Shading::Subtract, 0x404040, 1) == rgb565(0x404040), "Subtract takes the colour away from what is behind");
    check(shade(Shading::Multiply, 0xff8000, 1) == uint16_t(16 << 11 | 16 << 5), "Multiply tints what is behind");
    const uint16_t half = shade(Shading::Multiply, 0x000000, 0.5f);
    check(((half >> 5) & 63) > 8 && ((half >> 5) & 63) < 24, "a translucent Multiply fades toward white");
    check(shade(Shading::Subtract, 0x404040, 0) == rgb565(0x808080), "a transparent Subtract leaves the background");

    Description saved = base;
    saved.nodes[3].shading = Shading::Multiply;
    const auto bytes = encode_pack(saved, error);
    Description back;
    check(decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[3].shading == Shading::Multiply, "the package keeps the blend shading");
}


// TileMapLayer: Godot's tile layer with its TileSet's atlas, drawn as one overlay item, colliding as a static 2D body.
void tilemapTests(){
    std::string error;
    //a 4x2 atlas of 2x2 tiles: tile (0, 0) is red then green, tile (1, 0) is blue.
    const uint32_t red = 0xff0000ff, green = 0xff00ff00, blue = 0xffff0000;
    const std::vector<uint32_t> rgba = {red, green, blue, blue, red, green, blue, blue};
    TextureAsset atlas;
    check(makeTexture("res://tiles.png", 4, 2, reinterpret_cast<const uint8_t*>(rgba.data()), atlas, error), "tile atlas converts");
    const uint16_t r565 = rgb565(0xff0000), g565 = rgb565(0x00ff00), b565 = rgb565(0x0000ff);
    auto at = [](Runtime& r, int x, int y){ r.render(); return r.pixels()[size_t(y) * size_t(r.width()) + size_t(x)]; };

    //cells (0, 0) = tile 0, (1, 0) = tile 1, (0, 1) = tile 0 flipped; scaled 10x at (10, 20): 20 px cells.
    auto layerScene = [&](){
        Description d;
        d.nodes.push_back(node(1, -1, NodeType::Node2D, "World"));
        auto layer = node(2, 0, NodeType::TileMapLayer, "Ground");
        layer.texture = 0; layer.color = 0xffffff; layer.position = {10, 20, 0}; layer.scale = {10, 10, 1};
        auto& e = layer.extras();
        e.tile_size[0] = e.tile_size[1] = 2;
        e.setCell(0, 0, 0);
        e.setCell(1, 0, 1);
        e.setCell(0, 1, 0 | TileFlipH);
        d.nodes.push_back(layer);
        d.textures.push_back(atlas);
        return d;
    };

    {
        Description d = layerScene();
        check(d.nodes[1].more().cellsW == 2 && d.nodes[1].more().cellsH == 2 && d.nodes[1].more().cellAt(1, 1) == EmptyCell
              && d.nodes[1].more().cellAt(0, 1) == TileFlipH, "set cells grow the layer's grid");
        Runtime r;
        check(r.load(d, error), "a TileMapLayer scene loads");
        check(at(r, 15, 25) == r565 && at(r, 25, 25) == g565 && at(r, 35, 25) == b565 && at(r, 45, 35) == b565,
              "TileMapLayer draws its atlas tiles cell by cell");
        check(at(r, 15, 45) == g565 && at(r, 25, 45) == r565, "TRANSFORM_FLIP_H mirrors a tile in its cell");
        check(at(r, 35, 45) != b565 && at(r, 5, 25) != r565, "empty cells and outside the grid draw nothing");
        check(r.pick(15, 25) == 2 && r.pick(35, 45) != 2, "a TileMapLayer is picked on its tiles, not on its empty cells");

        //a negative cell grows the grid up and left
        Description grown = layerScene();
        grown.nodes[1].extras().setCell(-1, -1, 1);
        check(grown.nodes[1].more().cellsX == -1 && grown.nodes[1].more().cellsW == 3 && grown.nodes[1].more().cellAt(0, 0) == 0,
              "a cell left of and above the grid keeps the others where they were");
        Runtime g;
        check(g.load(grown, error) && at(g, 5, 15) == b565 && at(g, 15, 25) == r565, "cells at negative coordinates draw left of the origin");
        grown.nodes[1].extras().setCell(-1, -1, EmptyCell);
        grown.nodes[1].extras().trimCells();
        check(grown.nodes[1].more().cellsX == 0 && grown.nodes[1].more().cellsW == 2, "trimming drops the empty rows and columns");

        Description bad = layerScene();
        auto cells = std::make_shared<TileCells>(*bad.nodes[1].more().cells);
        cells->pop_back();
        bad.nodes[1].extras().cells = cells;
        Runtime b;
        check(!b.load(bad, error), "a TileMapLayer whose cells do not fill its grid is rejected");
    }

    //scripts: Godot's TileMapLayer API, Vector2i and TileSetAtlasSource's transform flags.
    {
        Description d = layerScene();
        d.nodes[1].scale = {1, 1, 1};
        d.scripts.push_back({"res://map.jet",
            "extends TileMapLayer\n"
            "func _ready():\n"
            "\tprint(get_cell_source_id(Vector2i(0, 0)), \" \", get_cell_source_id(Vector2i(5, 5)), \" \", get_cell_atlas_coords(Vector2i(1, 0)))\n"
            "\tprint(get_cell_alternative_tile(Vector2i(0, 1)) == TileSetAtlasSource.TRANSFORM_FLIP_H, \" \", get_used_cells().size())\n"
            "\tset_cell(Vector2i(3, 2), 0, Vector2i(1, 0), TileSetAtlasSource.TRANSFORM_FLIP_V)\n"
            "\tprint(get_cell_atlas_coords(Vector2i(3, 2)), \" \", get_used_cells_by_id(0, Vector2i(1, 0)).size())\n"
            "\terase_cell(Vector2i(1, 0))\n"
            "\tset_cell(Vector2i(0, 0))\n"
            "\tprint(get_used_cells().size(), \" \", local_to_map(Vector2(5.5, -0.5)), \" \", map_to_local(Vector2i(2, 1)), \" \", tile_size)\n"
            "\tvar c: Vector2i = Vector2i(2.7, -1.2)\n"
            "\tprint(c, \" \", get_surrounding_cells(c)[0])\n"
            "\tclear()\n"
            "\tprint(get_used_cells().size())\n", {}});
        d.nodes[1].script = 0;
        Runtime r;
        check(startScene(r, d), "a TileMapLayer script compiles and starts");
        const auto log = runLog(r);
        auto has = [&](const std::string& text){
            if(std::find(log.begin(), log.end(), text) != log.end()) return true;

            for(const auto& line : log) std::cerr << "  log: " << line << '\n';

            return false;
        };
        check(has("0 -1 (1.0, 0.0)"), "get_cell_source_id() and get_cell_atlas_coords()");
        check(has("true 3"), "get_cell_alternative_tile() and get_used_cells()");
        check(has("(1.0, 0.0) 2"), "set_cell() grows the layer; get_used_cells_by_id()");
        check(has("2 (2.0, -1.0) (5.0, 3.0) (2.0, 2.0)"), "erase_cell(), set_cell() without a tile, local_to_map(), map_to_local(), tile_size");
        check(has("(2.0, -1.0) (3.0, -1.0)"), "Vector2i() truncates; get_surrounding_cells()");
        check(has("0"), "clear() empties the layer");

        Description wrong = layerScene();
        wrong.scripts.push_back({"res://bad.jet", "extends TileMapLayer\nfunc _ready():\n\tset_cell(Vector2i(0, 0), 0, Vector2i(9, 0))\n", {}});
        wrong.nodes[1].script = 0;
        Runtime w;
        startScene(w, wrong);
        check(hasLog(w, "is not a tile of the TileSet", true), "set_cell() refuses atlas coordinates past the atlas");
    }

    //collision: solid tiles a CharacterBody2D walks on, one-way tiles it jumps through, and collision_enabled.
    {
        auto platformer = [&](TileCollision platform, bool enabled, float jump){
            Description d;
            d.nodes.push_back(node(1, -1, NodeType::Node2D, "World"));
            //16 px tiles of a 32x16 atlas: tile 0 solid, tile 1 per `platform`; a floor at row 25 (y 400), a platform at row 19.
            auto layer = node(2, 0, NodeType::TileMapLayer, "Level");
            layer.texture = 0;
            auto& e = layer.extras();
            e.tile_size[0] = e.tile_size[1] = 16;
            e.tileCollision = {uint8_t(TileCollision::Solid), uint8_t(platform)};
            e.collision_enabled = enabled;

            for(int x = -20; x < 40; ++x){
                e.setCell(x, 25, 0);
                e.setCell(x, 26, 0);
            }

            for(int x = -5; x < 5; ++x) e.setCell(x, 19, 1);

            d.nodes.push_back(layer);
            std::vector<uint32_t> pixels(32 * 16, 0xff808080);
            TextureAsset t;
            makeTexture("res://level.png", 32, 16, reinterpret_cast<const uint8_t*>(pixels.data()), t, error);
            d.textures.push_back(t);
            auto body = node(10, 0, NodeType::CharacterBody2D, "Player");
            body.position = {0, 370, 0};
            d.nodes.push_back(body);
            auto capsule = node(11, 2, NodeType::CollisionShape2D, "Shape");
            capsule.extras().collision = CollisionKind::Capsule; capsule.extras().radius = 10; capsule.extras().height = 30;
            d.nodes.push_back(capsule);
            d.scripts.push_back({"res://walker.jet",
                "extends CharacterBody2D\n@export var jump := 0.0\n"
                "func _ready():\n\tvelocity.y = -jump\n"
                "func _physics_process(delta):\n\tvelocity.y += 980 * delta\n\tmove_and_slide()\n", {}});
            d.nodes[2].script = 0;
            d.nodes[2].overrides.push_back({"jump", jetscript::Value(double(jump))});
            return d;
        };

        Runtime walk;
        check(startScene(walk, platformer(TileCollision::Solid, true, 0)), "a tile level scene starts");
        simulate(walk, 2);
        check(std::abs(positionOf(walk, 10).y - 385) < 1, "a CharacterBody2D stands on solid tiles");

        Runtime off;
        startScene(off, platformer(TileCollision::Solid, false, 0));
        simulate(off, 1);
        check(positionOf(off, 10).y > 420, "collision_enabled off: the tiles do not collide");

        //from the floor (feet at 400), a jump of 600 px/s peaks about 184 px up: past the platform at y 304-320.
        Runtime oneWay;
        startScene(oneWay, platformer(TileCollision::OneWay, true, 600));
        simulate(oneWay, 0.3f);
        const float rising = positionOf(oneWay, 10).y;
        simulate(oneWay, 2);
        check(rising < 300 && std::abs(positionOf(oneWay, 10).y - 289) < 1.5f, "one-way tiles: jumped through from below, landed on from above");

        Runtime ceiling;
        startScene(ceiling, platformer(TileCollision::Solid, true, 600));
        simulate(ceiling, 0.3f);
        check(positionOf(ceiling, 10).y > 330, "solid tiles stop a jump from below");
    }

    //the package keeps the cells, tile size and collision
    {
        Description d = layerScene();
        d.nodes[1].extras().tileCollision = {1, 2};
        d.nodes[1].extras().collision_enabled = false;
        auto bytes = encode_pack(d, error);
        Description back;
        check(!bytes.empty() && decode_pack(bytes.data(), bytes.size(), back, error) && back.nodes[1].type == NodeType::TileMapLayer,
              "a TileMapLayer exports");
        const NodeExtras& e = back.nodes[1].more();
        check(e.tile_size[0] == 2 && e.cellsW == 2 && e.cellsH == 2 && e.cellAt(1, 0) == 1 && e.cellAt(0, 1) == TileFlipH
              && e.tileCollision == std::vector<uint8_t>{1, 2} && !e.collision_enabled && bytes[4] == 23, "the package (v23) keeps the tiles");
    }
}

int main(int argc, char** argv){
    std::string error;
    bytecodeTests();
    materialTests();
    modelTests();
    physicsTests();
    particleTests();
    sceneTests();
    spriteTests();
    memoryTests();
    instancingTests();
    twodTests();
    physics2dTests();
    signalTests();
    tweenTests();
    animationPlayerTests();
    environmentTests();
    paletteTests();
    flareTests();
    postfxTests();
    blendTests();
    specularTests();
    canvasTests();
    waterTests();
    lodTests();
    gltfTests();
    tilemapTests();
    Runtime runtime;
    const Description base = scene();
    check(runtime.load(base, error), "valid scene loads");
    const auto initial = frame(runtime);
    check(runtime.triangles() > 0, "Jet rasterizes geometry");
    check(lit(initial) > 500, "cube appears in the editor view");

    //hierarchy: a child of a moved/rotated Node3D renders like the composed transform.
    {
        Description nested = base, flat = base;
        auto pivot = node(5, 0, NodeType::Node3D, "Pivot");
        pivot.position = {1, 0, 0}; pivot.rotation = {0, 90, 0};
        nested.nodes.push_back(pivot);
        //the cube is now a child of Pivot (index 4)
        nested.nodes[3].parent = 4;
        //keep parents before children
        std::swap(nested.nodes[3], nested.nodes[4]);
        nested.nodes[3].parent = 0;
        nested.nodes[4].parent = 3;
        nested.nodes[4].position = {1, 0.5f, 0};
        flat.nodes[3].position = {1, 0.5f, -1};
        flat.nodes[3].rotation = {0, 90, 0};
        check(renderScene(nested) == renderScene(flat), "child transform composes with parent (Godot conventions)");
        Description hidden = nested;
        hidden.nodes[3].visible = false;
        check(lit(renderScene(hidden)) < lit(renderScene(nested)), "hiding a parent hides its children");
        Description scaled = nested;
        scaled.nodes[3].scale = {2, 2, 2};
        check(renderScene(scaled) != renderScene(nested), "parent scale affects children");
    }

    //validation.
    {
        Description bad = base;
        bad.nodes.push_back(node(4, 0, NodeType::Node3D, "Other"));
        check(!runtime.load(bad, error), "reject duplicate ids");
        bad = base;
        bad.nodes.push_back(node(9, 0, NodeType::Node3D, "Cube"));
        check(!runtime.load(bad, error), "reject duplicate sibling names");
        bad = base;
        bad.nodes[3].scale.x = std::numeric_limits<float>::quiet_NaN();
        check(!runtime.load(bad, error), "reject NaN transforms");
        bad = base;
        bad.nodes[3].parent = 3;
        check(!runtime.load(bad, error), "reject parents after children");
        bad = base;
        bad.nodes[3].name = "a/b";
        check(!runtime.load(bad, error), "reject invalid names");
        check(runtime.description().nodes.size() == base.nodes.size(), "failed load keeps the previous scene");
    }

    //picking returns the node id.
    {
        check(runtime.load(base, error), "reload");
        int id = -1;
        const auto pixels = frame(runtime);

        for(int y = 0; y < Height && id < 0; y += 3)
            for(int x = 0; x < Width && id < 0; x += 3)
                if(pixels[y * Width + x] != rgb565(0x161c28)) id = runtime.pick(x, y);

        check(id == 4, "picking maps Jet geometry to the node id");
        check(runtime.pick(-1, 0) == -1, "reject pick outside the image");
    }

    //scripts: behaviour, exported overrides, stop restores the authored scene.
    {
        Description d = base;
        d.scripts.push_back({"res://spin.jet", "extends Node3D\n@export var speed := 90.0\n\nfunc _ready():\n\tprint(\"ready \", name)\n\nfunc _process(delta):\n\trotation_degrees.y += speed * delta\n"});
        d.nodes[3].script = 0;
        check(runtime.load(d, error), "scene with script loads");
        std::vector<ScriptDiagnostic> diagnostics;
        check(runtime.start(diagnostics), "scripts compile and start");
        check(hasLog(runtime, "ready Cube", false), "print() from _ready reaches the log");
        runtime.use_editor_camera(true);
        const auto before = frame(runtime);

        for(int i = 0; i < 10; ++i) runtime.update(0.05f);

        check(frame(runtime) != before, "_process rotates the cube");
        runtime.stop();
        check(frame(runtime) == initial, "stop restores the authored frame");
        d.nodes[3].overrides.push_back({"speed", jetscript::Value(0)});
        check(runtime.load(d, error) && runtime.start(diagnostics), "override loads");
        runtime.use_editor_camera(true);
        const auto still = frame(runtime);

        for(int i = 0; i < 10; ++i) runtime.update(0.05f);

        check(frame(runtime) == still, "scene override of an exported variable (int to float)");
    }

    //scene camera is used while playing.
    {
        Description d = base;
        check(playScene(d) != renderScene(d), "play uses the Camera3D, edit uses the editor camera");
    }

    //get_node, $ paths and value-type write-back.
    {
        Description d = base, moved = base;
        d.scripts.push_back({"res://root.jet", "extends Node3D\nfunc _ready():\n\t$Cube.position.x = 1.5\n\tget_node(\"Cube\").rotation_degrees.y = 30\n"});
        d.nodes[0].script = 0;
        moved.nodes[3].position.x = 1.5f;
        moved.nodes[3].rotation.y = 30;
        check(playScene(d) == playScene(moved), "$Cube.position.x = ... writes the property back");
    }

    //input actions.
    {
        Description d = base;
        d.scripts.push_back({"res://move.jet", "extends Node3D\nfunc _process(delta):\n\tposition.x += Input.get_axis(\"ui_left\", \"ui_right\") * 2.0 * delta\n"});
        d.nodes[3].script = 0;
        check(playScene(d, 0.5f, UiRight) != playScene(d, 0.5f, 0), "Input.get_axis follows the pressed actions");
        //the project's own actions (Input Map): bit i = actions[i].
        Description custom = base;
        custom.actions.push_back({"jump", {"J"}});
        custom.scripts.push_back({"res://jump.jet", "extends Node3D\nfunc _process(delta):\n\tif Input.is_action_pressed(\"jump\"):\n\t\tposition.y += 2.0 * delta\n"});
        custom.nodes[3].script = 0;
        check(playScene(custom, 0.5f, 1u << 6) != playScene(custom, 0.5f, 0), "custom Input Map actions drive scripts");
        Description unknown = custom;
        unknown.actions.pop_back();
        Runtime r;
        std::vector<ScriptDiagnostic> diagnostics;
        r.load(unknown, error);
        r.start(diagnostics);
        r.update(0.1f);
        check(hasLog(r, "The InputMap action \"jump\" does not exist.", true), "unknown actions report Godot's error");
        const auto bytes = encode_pack(custom, error);
        Description back;
        check(decode_pack(bytes.data(), bytes.size(), back, error) && back.actions.size() == 7 && back.actions[6].name == "jump"
              && back.actions[6].keys == std::vector<std::string>{"J"} && back.actions[4].keys[1] == "Enter", "the package keeps the Input Map");
        Description bad = custom;
        bad.actions.push_back({"jump", {}});
        Description spaced = custom;
        spaced.actions.back().name = "jump high";
        check(!r.load(bad, error) && !r.load(spaced, error), "duplicate or invalid action names are rejected");
    }

    //a press counts once per physics tick sequence and once per frame, whatever the frame rate.
    {
        Description d = base;
        d.scripts.push_back({"res://press.jet", "extends Node3D\nfunc _physics_process(delta):\n"
                             "\tif Input.is_action_just_pressed(\"ui_accept\"):\n\t\tposition.x += 1.0\n"
                             "func _process(delta):\n\tif Input.is_action_just_pressed(\"ui_accept\"):\n\t\tposition.y += 1.0\n"});
        d.nodes[3].script = 0;
        Runtime r;
        std::vector<ScriptDiagnostic> diagnostics;
        NodeDesc cube;
        r.load(d, error);
        r.start(diagnostics);
        r.set_input(UiAccept);
        //two ticks in one frame
        r.update(0.034f);
        r.node_state(d.nodes[3].id, cube);
        const float y = d.nodes[3].position.y;
        check(cube.position.x == 1 && cube.position.y == y + 1, "a press seen by two ticks of the same frame counts once");
        r.set_input(0);
        r.update(0.02f);
        r.set_input(UiAccept);
        //no tick in this frame
        r.update(0.005f);
        r.update(0.01f);
        r.node_state(d.nodes[3].id, cube);
        check(cube.position.x == 2 && cube.position.y == y + 2, "a press in a frame without ticks reaches the next tick");
    }

    //queue_free removes the node (and its children) at the end of the frame.
    {
        Description d = base, without = base;
        d.scripts.push_back({"res://free.jet", "extends Node3D\nfunc _ready():\n\t$Cube.queue_free()\n"});
        d.nodes[0].script = 0;
        without.nodes[3].visible = false;
        check(playScene(d) == playScene(without), "queue_free hides the node");
    }

    //errors: compile diagnostics and runtime errors with location.
    {
        Description d = base;
        d.scripts.push_back({"res://bad.jet", "extends Node3D\nfunc _process(delta):\n\tposition.x += undefined_name\n"});
        d.nodes[3].script = 0;
        std::vector<ScriptDiagnostic> diagnostics;
        check(runtime.load(d, error) && !runtime.start(diagnostics), "compile errors block play");
        check(!diagnostics.empty() && diagnostics[0].line == 3 && diagnostics[0].path == "res://bad.jet", "compile error reports file and line");
        d.scripts[0].source = "extends Node3D\nvar target = null\nfunc _process(delta):\n\ttarget.position.x = 1\n";
        check(runtime.load(d, error) && runtime.start(diagnostics), "valid script starts");
        runtime.update(0.016f);
        bool located = false;

        for(const auto& line : runtime.take_log()) located = located || (line.error && line.path == "res://bad.jet" && line.line == 4);

        check(located, "runtime error reports file and line");
        //the game keeps running after an error
        runtime.update(0.016f);
        d.scripts[0].source = "extends Camera3D\n";
        check(runtime.load(d, error) && runtime.start(diagnostics), "start with mismatched base still runs");
        check(hasLog(runtime, "Camera3D", true), "mismatched script base class is reported");
    }

    //package round trip (version 3: scripts as bytecode) with overrides.
    {
        Description d = base;
        d.scripts.push_back({"res://spin.jet", "extends Node3D\n@export var speed := 1.0\n", {}});
        d.nodes[3].script = 0;
        d.nodes[3].overrides.push_back({"speed", jetscript::Value(2.5)});
        d.nodes[3].overrides.push_back({"tint", jetscript::Value(jetscript::Color{1, 0.5f, 0})});
        auto pack = encode_pack(d, error);
        Description decoded;
        check(!pack.empty() && decode_pack(pack.data(), pack.size(), decoded, error), "pack round trip");
        check(decoded.nodes.size() == d.nodes.size() && decoded.nodes[3].name == "Cube" && decoded.scripts[0].source.empty()
              && !decoded.scripts[0].bytecode.empty(), "pack keeps names and ships bytecode, not source");
        check(decoded.nodes[3].overrides.size() == 2 && decoded.nodes[3].overrides[0].value.asReal() == 2.5f
              && decoded.nodes[3].overrides[1].value.type() == jetscript::Type::Color, "pack keeps typed overrides");
        check(!decode_pack(pack.data(), pack.size() - 1, decoded, error), "reject truncated pack");
        pack.push_back(0);
        check(!decode_pack(pack.data(), pack.size(), decoded, error), "reject trailing bytes");
        std::vector<uint8_t> v2 = {'J', 'E', 'T', 'P', 2, 0, 0, 0, 0, 0, 0, 0};
        check(!decode_pack(v2.data(), v2.size(), decoded, error), "reject older packs");
        Description broken = base;
        broken.scripts.push_back({"res://bad.jet", "extends Node3D\nfunc _process(delta):\n\tposition += 1\n", {}});
        broken.nodes[3].script = 0;
        check(encode_pack(broken, error).empty() && error.find("res://bad.jet:3") != std::string::npos, "export reports compile errors");
    }

    //scripts run from a package exactly as from source (coverage script and exported overrides).
    {
        Description d = base;
        d.scripts.push_back({"res://coverage.jet", coverageScript, {}});
        d.nodes[0].script = 0;
        d.nodes[0].overrides.push_back({"speed", jetscript::Value(4)});
        Runtime fromSource, fromPack;
        std::vector<ScriptDiagnostic> diagnostics;
        check(fromSource.load(d, error) && fromSource.start(diagnostics), "coverage script runs from source");

        for(const auto& e : diagnostics) std::cerr << e.line << ": " << e.message << '\n';

        const auto pack = encode_pack(d, error);
        Description decoded;
        check(decode_pack(pack.data(), pack.size(), decoded, error) && fromPack.load(decoded, error) && fromPack.start(diagnostics),
              "coverage script runs from bytecode");
        const auto expected = runLog(fromSource), actual = runLog(fromPack);
        check(!expected.empty() && expected[0] == "t 39 7.63 6 runother 9 6 true 4.0", "coverage script computes the expected values");
        check(!expected.empty() && expected == actual, "bytecode output matches source output");

        if(expected != actual || expected.empty())
            for(const auto& line : expected) std::cerr << "source: " << line << '\n';

        fromSource.update(0.1f); fromPack.update(0.1f);
        check(frame(fromSource) == frame(fromPack), "bytecode renders the same frame");
        //corrupted bytecode inside a package: start() reports it instead of running.
        decoded.scripts[0].bytecode[decoded.scripts[0].bytecode.size() / 2] ^= 0xff;
        check(fromPack.load(decoded, error) && !fromPack.start(diagnostics) && !diagnostics.empty(), "corrupted bytecode is reported");
    }

    //package for the VM-only desktop player test (ctest "player").
    if(argc > 1){
        Description d = base;
        d.scripts.push_back({"res://sample.jet", "extends Node3D\nfunc _ready():\n\tprint(\"sample ready\")\nfunc _process(delta):\n\trotate_y(delta)\n", {}});
        d.nodes[3].script = 0;
        const auto pack = encode_pack(d, error);
        std::ofstream(argv[1], std::ios::binary).write(reinterpret_cast<const char*>(pack.data()), std::streamsize(pack.size()));
        check(!pack.empty(), "sample package written");
    }

    //deleting meshes removes geometry.
    {
        Description d = base;
        d.nodes.pop_back();
        check(runtime.load(d, error), "scene without meshes loads");
        frame(runtime);
        check(runtime.triangles() == 0, "no geometry without meshes");
    }

    if(failures){ std::cerr << failures << " runtime test(s) failed\n"; return 1; }
    std::cout << "PASS: hierarchy, Godot transforms, validation, picking, scripts, input, queue_free, errors, bytecode, textures, materials, sky, OBJ import, quantization, Quad/Torus, reflections, 2D nodes, draw order, resolution, physics, particles, input map, scenes, autoloads, Sprite3D, plain Control, slim nodes, RAM estimate, instantiate, 2D nodes, 2D physics, signals, Timer, scene connections, tweens, AnimationPlayer, fog, visibility range, palette cycling, lens flare, post-processing, pack v19, tile layers\n";
}
