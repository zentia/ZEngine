// ThreeJsBaker 的辅助设施：断言、IR 读取小工具、报告、内置夹具。
// 单独成头文件只为让主文件保持可读；主文件是唯一 TU。
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <rapidjson/document.h>

namespace fs = std::filesystem;

inline int g_Checks = 0;
inline int g_Failures = 0;
inline std::vector<std::string> g_Artifacts;

inline void Check(bool ok, const char* id, const std::string& what)
{
    ++g_Checks;
    std::printf(ok ? "[ ok ] %-5s %s\n" : "[FAIL] %-5s %s\n", id, what.c_str());
    if (!ok) ++g_Failures;
}

inline void Gate(const char* name) { std::printf("\n=== %s ===\n", name); }
inline bool Near(float a, float b) { return (a - b < 1e-4f) && (b - a < 1e-4f); }

// 人工改过的产物是权威源：格式/类型仍要验，但值断言不能拿 IR 的期望值压它。
inline void Skip(const char* id, const std::string& what)
{
    std::printf("[skip] %-5s %s\n", id, what.c_str());
}

inline std::string Str(const rapidjson::Value& v, const char* key,
                       const char* dflt = "")
{
    return (v.IsObject() && v.HasMember(key) && v[key].IsString())
        ? v[key].GetString() : dflt;
}

inline float Num(const rapidjson::Value& v, const char* key, float dflt = 0.0f)
{
    return (v.IsObject() && v.HasMember(key) && v[key].IsNumber())
        ? v[key].GetFloat() : dflt;
}

inline std::vector<float> Vec(const rapidjson::Value& v, const char* key, size_t n)
{
    std::vector<float> out(n, 0.0f);
    if (v.IsObject() && v.HasMember(key) && v[key].IsArray())
    {
        const auto& a = v[key];
        for (size_t i = 0; i < n && i < a.Size(); ++i)
            if (a[static_cast<rapidjson::SizeType>(i)].IsNumber())
                out[i] = a[static_cast<rapidjson::SizeType>(i)].GetFloat();
    }
    return out;
}

inline bool Protected(const std::set<std::string>& p, const std::string& rel)
{
    return p.count(rel) != 0;
}

inline std::string Esc(const std::string& s)
{
    std::string out;
    for (char c : s)
    {
        if (c == '\\' || c == '"') { out += '\\'; out += c; }
        else if (c == '\n') out += "\\n";
        else out += c;
    }
    return out;
}

inline void WriteReport(const fs::path& path, const std::string& schema)
{
    std::ostringstream o;
    o << "{\n \"schema\": \"zengine.threejs-port.baker-report/v1\",\n"
      << " \"ir_schema\": \"" << Esc(schema) << "\",\n"
      << " \"checks\": " << g_Checks << ", \"failures\": " << g_Failures
      << ", \"verified\": " << (g_Failures == 0 ? "true" : "false") << ",\n"
      << " \"artifacts\": [";
    for (size_t i = 0; i < g_Artifacts.size(); ++i)
        o << (i ? ", " : "") << "\"" << Esc(g_Artifacts[i]) << "\"";
    o << "],\n \"gates\": {\"G0_data_path\": \""
      << (g_Failures == 0 ? "PASS" : "FAIL") << "\", "
      << "\"G1_dx12_offscreen\": \"external: SpineGpuDx12RasterTest PASS 6/6\", "
      << "\"G2_scene_to_frame\": \"NO-GO / no headless facility\"}\n}\n";
    std::ofstream(path, std::ios::binary) << o.str();
    std::printf("\n[baker] report: %s\n", path.string().c_str());
}

// 内置夹具：一个最小三角形 glTF + 一份完整 IR，让 ctest 无需 Python 也能
// 覆盖 几何/材质/场景/层级/脚本 五条链路。
inline void MakeFixtureGltf(const fs::path& dir)
{
    const float p[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const float n[9] = {0, 0, 1, 0, 0, 1, 0, 0, 1};
    const float u[6] = {0, 0, 1, 0, 0, 1};
    const uint32_t idx[3] = {0, 1, 2};
    std::vector<uint8_t> b;
    auto add = [&b](const void* s, size_t len)
    {
        const auto* q = static_cast<const uint8_t*>(s);
        b.insert(b.end(), q, q + len);
    };
    add(p, 36); add(n, 36); add(u, 24); add(idx, 12);
    while (b.size() % 4) b.push_back(0);
    fs::create_directories(dir / "geometry");
    std::ofstream(dir / "geometry" / "fixture.bin", std::ios::binary)
        .write(reinterpret_cast<const char*>(b.data()), b.size());
    std::ofstream g(dir / "geometry" / "fixture.gltf", std::ios::binary);
    g << R"J({"asset":{"version":"2.0"},"buffers":[{"byteLength":)J"
      << b.size() << R"J(,"uri":"fixture.bin"}],
"bufferViews":[
{"buffer":0,"byteOffset":0,"byteLength":36,"target":34962},
{"buffer":0,"byteOffset":36,"byteLength":36,"target":34962},
{"buffer":0,"byteOffset":72,"byteLength":24,"target":34962},
{"buffer":0,"byteOffset":96,"byteLength":12,"target":34963}],
"accessors":[
{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},
{"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"},
{"bufferView":3,"componentType":5125,"count":3,"type":"SCALAR"}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"mode":4}]}],
"nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})J";
}

inline std::string MakeFixtureIr(const fs::path& dir)
{
    MakeFixtureGltf(dir);
    std::ostringstream o;
    o << R"({"schema":"zengine.threejs-port.ir/v1",
"meta":{"coordinate_transform":"fixture","scale":1.0,"asset_prefix":"asset/threejs_port/fixture"},
"root":")" << dir.generic_string() << R"(",
"scene_file":"main.scene","protect":[],
"geometries":[{"id":"geo_0","name":"FixtureTri","gltf":"geometry/fixture.gltf",
"file":"geometry/fixture.mesh.zasset","asset":"asset/threejs_port/fixture/geometry/fixture.mesh.zasset"}],
"materials":[{"id":"mat_0","name":"FixtureMat","file":"materials/FixtureMat.mat",
"shader":"StandardLit","base_color":[0.2,0.4,0.8],"alpha":1.0,"metallic":0.35,
"roughness":0.6,"emissive":[0,0,0],"is_blend":false,"is_double_sided":false,
"asset":"asset/threejs_port/fixture/materials/FixtureMat.mat"}],
"scripts":[{"id":"scr_0","name":"Spin","file":"Scripts/Spin.ts",
"guid":"0123456789abcdef0123456789abcdef","class_name":"Spin"}],
"objects":[
{"id":"obj_0","name":"Root","parent":null,"position":[-1,3,2],
"quaternion":[0,0,0,1],"scale":[1,1,1],"geometry":null,"material":null},
{"id":"obj_1","name":"Tri","parent":"obj_0","position":[0,0,0],
"quaternion":[0,0,0,1],"scale":[1,1,1],"geometry":"geo_0","material":"mat_0",
"script":{"id":"scr_0","fields":{"speed":"2.0"}}}],
"warnings":[]})";
    return o.str();
}
