// =============================================================================
// three.js -> ZEngine 适配流水线：最小可行性门（headless）
//
//   cmake -B build -DZENGINE_BUILD_THREEJS_PORT_FEASIBILITY_TEST=ON
//   cmake --build build --target ThreeJsPortFeasibilityTest --config Debug
//   ctest --test-dir build -C Debug -R ThreeJsPortFeasibilityTest
//
// 为什么要有这道门
// ----------------
// 计划中的流水线是「three.js 工程 -> 几何 .zasset / .mat YAML / .scene YAML /
// TS 组件」，见 doc/GPU_SPINE_INTERCHANGE_FORMAT.md 的跨引擎适配范式：
//   「接入前先确认渲染路径，不要做完格式才发现宿主吃不下」(§0.2)。
// 所以这里**不写转换器**，只回答一个 Go/No-Go 问题：
// 转换流水线产出的那几类资产，ZEngine 能不能真的加载、驱动、改参数？
//
// 判据分层（照 doc/GPU_SPINE_NO_SSBO_VERIFY.md 的 G0/G1/G2 清单）：
//   G0-A  几何：three.js 常用 glTF -> GltfMeshReader -> MeshData
//   G0-B  cook：MeshData -> .zasset -> 引擎二进制读回
//   G0-C  材质：PBR 参数 -> .mat YAML -> 引擎读回 + 参数可改
//   G0-D  场景：对象图 -> .scene YAML -> 引擎读回 + 引用不解体
//   G0-E  逻辑：animate() 同构的 OnUpdate(dt) -> Transform 每帧变化
//   G1    渲染承载：由外部 headless target SpineGpuDx12RasterTest 证明
//                   （DX12 离屏 RT + readback 真出像素）；本门只查「渲染输入齐了没」
//   G2    全链路出画面：NO-GO / 未过闸门 —— 见文件末尾说明
//
// ⚠️ 本门刻意不做的假成功：
//   * 不检查「文件写出来了就算通过」——每个产物都必须经引擎自己的 reader 读回；
//   * 不用手写 YAML 冒充产物 —— 一律走 AssetManager::WriteObjectsToYaml，
//     与 SceneGenTool / AssetMigrator 同一套 writer，格式不会漂；
//   * 不把 G2 伪装成 PASS —— 仓库没有 headless 的「.scene -> 一帧画面」设施。
//
// 退出码：0 = G0 全过；1 = 有 FAIL；77 = 环境前置失败（同其余 smoke test）。
// =============================================================================

#include "Editor/AssetPipeline/MeshImporter/GltfMeshReader.h"

#include "Runtime/BaseClasses/GameObject.h"
#include "Runtime/BaseClasses/ObjectManager.h"
#include "Runtime/BaseClasses/Type.h"
#include "Runtime/Core/Base/SystemRegistry.h"
#include "Runtime/Core/Math/Vector3.h"
#include "Runtime/Core/Math/Vector4.h"
#include "Runtime/Function/Framework/Component/Component.h"
#include "Runtime/Function/Framework/Component/Mesh/BaseRenderer.h"
#include "Runtime/Function/Framework/Component/Mesh/MeshFilter.h"
#include "Runtime/Function/Framework/Component/Mesh/MeshRenderer.h"
#include "Runtime/Function/Framework/Component/Transform/Transform.h"
#include "Runtime/RegisterRuntime.h"
#include "Runtime/Resource/Asset/AssetManager.h"
#include "Runtime/Resource/Asset/RuntimeAssetManager.h"
#include "Runtime/Resource/ResType/Common/Level.h"
#include "Runtime/Resource/ResType/Components/Mesh.h"
#include "Runtime/Resource/ResType/Data/Material.h"
#include "Runtime/Resource/ResType/Data/MeshData.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace
{
    int g_Checks = 0;
    int g_Failures = 0;

    void Check(bool ok, const char* id, const char* what)
    {
        ++g_Checks;
        if (ok)
        {
            std::printf("[ ok ] %-5s %s\n", id, what);
        }
        else
        {
            ++g_Failures;
            std::printf("[FAIL] %-5s %s\n", id, what);
        }
    }

    void Gate(const char* name)
    {
        std::printf("\n=== %s ===\n", name);
    }

    bool Near(float a, float b)
    {
        return std::fabs(a - b) < 1.0e-4f;
    }

    /// 同其余 smoke test：Low IL 进程写不了系统 %TEMP%，产物必须落到可写处。
    void EnsureWritableTempDir(const char* argv0)
    {
        namespace fs = std::filesystem;
        const fs::path temp = fs::temp_directory_path();
        const fs::path probe = temp / "zengine_threejs_feasibility_probe.tmp";
        {
            std::ofstream out(probe, std::ios::binary);
            if (out)
            {
                out.close();
                std::error_code ignored;
                fs::remove(probe, ignored);
                return;
            }
        }

        std::error_code ec;
        fs::path fallback = fs::absolute(argv0, ec).parent_path() / "_smoke_tmp";
        if (ec)
        {
            fallback = fs::current_path(ec) / "_smoke_tmp";
        }
        fs::create_directories(fallback, ec);
        const std::string value = fallback.string();
#if defined(_MSC_VER)
        _putenv_s("TMP", value.c_str());
        _putenv_s("TEMP", value.c_str());
#else
        setenv("TMPDIR", value.c_str(), 1);
#endif
        std::printf("[smoke] system temp is not writable; using %s\n", value.c_str());
    }

    void WriteBytes(const std::filesystem::path& p, const std::vector<uint8_t>& bytes)
    {
        std::ofstream out(p, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }

    void WriteText(const std::filesystem::path& p, const std::string& text)
    {
        std::ofstream out(p, std::ios::binary);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
    }

    void AppendFloats(std::vector<uint8_t>& out, const std::vector<float>& values)
    {
        for (float v : values)
        {
            uint8_t b[4];
            std::memcpy(b, &v, 4);
            out.insert(out.end(), b, b + 4);
        }
    }

    void AppendU16(std::vector<uint8_t>& out, const std::vector<uint16_t>& values)
    {
        for (uint16_t v : values)
        {
            out.push_back(static_cast<uint8_t>(v & 0xFF));
            out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        }
    }

    /// 一个 three.js `new THREE.BoxGeometry(2,2,2)` 等价物：6 面 x 4 顶点 = 24，
    /// 36 个 uint16 索引。刻意不用仓库已有的三角形夹具 —— 转换流水线面对的是
    /// 真实模型，三角形太容易把「顶点/索引数量对不上」这类问题放过。
    struct CubeFixture
    {
        std::vector<float> positions;
        std::vector<float> normals;
        std::vector<float> uvs;
        std::vector<uint16_t> indices;
    };

    CubeFixture MakeCube()
    {
        struct Face
        {
            float nx, ny, nz;
            float corners[4][3];
        };
        static const Face kFaces[6] = {
            { 1, 0, 0, {{ 1,-1,-1},{ 1,-1, 1},{ 1, 1, 1},{ 1, 1,-1}}},
            {-1, 0, 0, {{-1,-1, 1},{-1,-1,-1},{-1, 1,-1},{-1, 1, 1}}},
            { 0, 1, 0, {{-1, 1,-1},{ 1, 1,-1},{ 1, 1, 1},{-1, 1, 1}}},
            { 0,-1, 0, {{-1,-1, 1},{ 1,-1, 1},{ 1,-1,-1},{-1,-1,-1}}},
            { 0, 0, 1, {{-1,-1, 1},{ 1,-1, 1},{ 1, 1, 1},{-1, 1, 1}}},
            { 0, 0,-1, {{ 1,-1,-1},{-1,-1,-1},{-1, 1,-1},{ 1, 1,-1}}},
        };
        static const float kUv[4][2] = {{0,0},{1,0},{1,1},{0,1}};

        CubeFixture c;
        for (int f = 0; f < 6; ++f)
        {
            for (int v = 0; v < 4; ++v)
            {
                c.positions.push_back(kFaces[f].corners[v][0]);
                c.positions.push_back(kFaces[f].corners[v][1]);
                c.positions.push_back(kFaces[f].corners[v][2]);
                c.normals.push_back(kFaces[f].nx);
                c.normals.push_back(kFaces[f].ny);
                c.normals.push_back(kFaces[f].nz);
                c.uvs.push_back(kUv[v][0]);
                c.uvs.push_back(kUv[v][1]);
            }
            const uint16_t base = static_cast<uint16_t>(f * 4);
            c.indices.push_back(base + 0);
            c.indices.push_back(base + 1);
            c.indices.push_back(base + 2);
            c.indices.push_back(base + 0);
            c.indices.push_back(base + 2);
            c.indices.push_back(base + 3);
        }
        return c;
    }

    /// 布局（每段 4 字节对齐）：
    ///   0..287    POSITION  (24 x VEC3 float)
    ///   288..575  NORMAL    (24 x VEC3 float)
    ///   576..767  TEXCOORD  (24 x VEC2 float)
    ///   768..839  INDICES   (36 x uint16)
    std::vector<uint8_t> MakeCubeBuffer(const CubeFixture& c)
    {
        std::vector<uint8_t> buf;
        AppendFloats(buf, c.positions);
        AppendFloats(buf, c.normals);
        AppendFloats(buf, c.uvs);
        AppendU16(buf, c.indices);
        while (buf.size() % 4 != 0)
        {
            buf.push_back(0);
        }
        return buf;
    }

    std::string MakeCubeGltfJson(size_t byte_length, const char* bin_name)
    {
        return std::string(R"JSON({ "asset": { "version": "2.0" }, "buffers": [ { "byteLength": )JSON")
             + std::to_string(byte_length) + R"JSON(, "uri": ")JSON" + bin_name
             + R"JSON(" } ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0,   "byteLength": 288 },
    { "buffer": 0, "byteOffset": 288, "byteLength": 288 },
    { "buffer": 0, "byteOffset": 576, "byteLength": 192 },
    { "buffer": 0, "byteOffset": 768, "byteLength": 72  }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 24, "type": "VEC3", "min": [-1,-1,-1], "max": [1,1,1] },
    { "bufferView": 1, "componentType": 5126, "count": 24, "type": "VEC3" },
    { "bufferView": 2, "componentType": 5126, "count": 24, "type": "VEC2" },
    { "bufferView": 3, "componentType": 5123, "count": 36, "type": "SCALAR" }
  ],
  "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2 }, "indices": 3 } ] } ],
  "nodes": [ { "mesh": 0 } ],
  "scenes": [ { "nodes": [ 0 ] } ],
  "scene": 0
})JSON";
    }

    /// animate() / rAF 的同构探针：three.js 里写 `obj.rotation.y += 0.01`，
    /// ZEngine 里就是 Behaviour.OnUpdate(dt) 里 `p.x += speed * dt`。
    /// 这里用 C++ Component::Tick 验证「每帧回调能改 Transform」这条骨架，
    /// 不引入 QuickJS / tsc —— TS 链路由 ScriptComponentSmokeTest 单独覆盖。
    class SpinProbe : public Component
    {
    public:
        explicit SpinProbe(Transform* target) : m_Target(target) {}

        float speed = 2.0f;
        int updates = 0;

        void Tick(float delta_time) override
        {
            ++updates;
            Vector3 p = m_Target->GetLocalPosition();
            p.x += speed * delta_time;
            m_Target->SetLocalPosition(p);
        }

    private:
        Transform* m_Target = nullptr;
    };
}  // namespace

int main(int argc, char** argv)
{
    (void)argc;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    EnsureWritableTempDir(argv[0]);

    std::printf("=== three.js -> ZEngine 适配流水线：最小可行性门 ===\n");

    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root = fs::temp_directory_path() / "zengine_threejs_port_feasibility";
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    std::printf("[smoke] output dir: %s\n", root.string().c_str());

    // ---- G0-A 几何 ---------------------------------------------------------
    Gate("G0-A  glTF -> GltfMeshReader -> MeshData");

    const CubeFixture cube = MakeCube();
    const std::vector<uint8_t> bin = MakeCubeBuffer(cube);
    const fs::path gltf_path = root / "cube.gltf";
    const fs::path bin_path = root / "cube.bin";
    WriteBytes(bin_path, bin);
    WriteText(gltf_path, MakeCubeGltfJson(bin.size(), "cube.bin"));

    Check(fs::exists(gltf_path, ec) && fs::exists(bin_path, ec), "A1",
          "authored a BoxGeometry-equivalent .gltf + .bin");
    Check(bin.size() == 840, "A2", "buffer layout is 840 bytes (24 verts / 36 indices)");

    MeshData source_mesh;
    std::string error;
    std::vector<std::string> warnings;
    const bool read_ok = zgltf::ReadGltfMeshGeometry(gltf_path, 1.0f, source_mesh, error, warnings);
    Check(read_ok, "A3", "ReadGltfMeshGeometry succeeds");
    if (!read_ok)
    {
        std::printf("       error: %s\n", error.c_str());
    }
    Check(error.empty() && warnings.empty(), "A4", "no error / no silent downgrade warning");
    // ⚠️ 实测语义（GltfMeshReader.cpp:339-389）：reader 是按索引逐个 push Vertex，
    // 把索引化几何**展开成非索引三角形列表**，index_buffer 重写为 0..N-1。
    // 所以 24 源顶点 / 36 索引进来是 36 个 Vertex，不是 24。这是适配流水线
    // 必须登记的语义差异：顶点数会膨胀，逐位对拍不能拿源顶点数当判据。
    Check(source_mesh.vertex_buffer.size() == 36, "A5",
          "24 src verts / 36 indices expand to 36 Vertices (triangle-list semantics)");
    Check(source_mesh.index_buffer.size() == 36, "A6", "36 indices survive the import");
    bool sequential = source_mesh.index_buffer.size() == 36;
    for (size_t i = 0; i < source_mesh.index_buffer.size(); ++i)
    {
        if (source_mesh.index_buffer[i] != static_cast<int>(i))
        {
            sequential = false;
            break;
        }
    }
    Check(sequential, "A6b", "index_buffer rewritten to 0..35 (proves expansion, not a guess)");
    if (!source_mesh.vertex_buffer.empty())
    {
        const Vertex& v0 = source_mesh.vertex_buffer.front();
        Check(Near(v0.nx * v0.nx + v0.ny * v0.ny + v0.nz * v0.nz, 1.0f), "A7",
              "first normal is unit length (not a zero / garbage normal)");
        Check(Near(v0.u, 0.0f) && Near(v0.v, 0.0f), "A8", "UV channel survives");
    }
    else
    {
        Check(false, "A7", "first normal is unit length");
        Check(false, "A8", "UV channel survives");
    }
    if (!read_ok || source_mesh.vertex_buffer.size() != 36)
    {
        std::printf("\nG0-A FAILED: cannot continue without geometry.\n");
        return 1;
    }

    // ---- bring up the minimal runtime -------------------------------------
    // 同 SceneGenTool / YamlRoundTripSmokeTest Y8：RegisterRuntime + 轻量
    // RuntimeAssetManager，不拉 WorldManager / RHI / physics。
    RegisterRuntime();
    REGISTER_SYSTEM_AS(RuntimeAssetManager, AssetManager);

    ObjectManager* om = GET_SYSTEM(ObjectManager);
    AssetManager* am = GET_SYSTEM(AssetManager);
    Check(om != nullptr && am != nullptr, "A9", "ObjectManager + AssetManager are reachable");
    if (om == nullptr || am == nullptr)
    {
        return 77;
    }

    // ---- G0-B cook: MeshData -> .zasset -> engine binary readback ----------
    Gate("G0-B  geometry -> .zasset -> ReadObjectsFromBinary");

    MeshData* mesh_object = static_cast<MeshData*>(om->Produce(TypeOf<MeshData>(), 0));
    Check(mesh_object != nullptr, "B1", "MeshData is a registered, producible Object");
    if (mesh_object == nullptr)
    {
        return 1;
    }
    om->AllocateAndAssignInstanceID(mesh_object);
    mesh_object->vertex_buffer = source_mesh.vertex_buffer;
    mesh_object->index_buffer = source_mesh.index_buffer;

    const fs::path mesh_zasset = root / "cube.mesh.zasset";
    const bool zasset_written = am->WriteObjectToDiskThreadSafe(mesh_zasset, *mesh_object);
    Check(zasset_written, "B2", "engine writes the cooked .zasset");
    Check(fs::exists(mesh_zasset, ec) && fs::file_size(mesh_zasset, ec) > 0, "B3",
          "and the file is non-empty on disk");

    std::vector<std::pair<int64_t, Object*>> binary_objects;
    const bool binary_read = am->ReadObjectsFromBinary(mesh_zasset, binary_objects);
    Check(binary_read, "B4", "engine reads the .zasset back (not just 'file exists')");
    Check(binary_objects.size() == 1, "B5", "one hydrated object");
    if (binary_read && binary_objects.size() == 1)
    {
        MeshData* hydrated = static_cast<MeshData*>(binary_objects[0].second);
        Check(std::string(hydrated->GetTypeName()) == "MeshData", "B6", "type tag is MeshData");
        Check(hydrated->vertex_buffer.size() == 36 && hydrated->index_buffer.size() == 36, "B7",
              "expanded vertex/index counts survive the binary round-trip");
        if (!hydrated->vertex_buffer.empty())
        {
            Check(Near(hydrated->vertex_buffer[0].px, source_mesh.vertex_buffer[0].px), "B8",
                  "first position is byte-faithful");
        }
        else
        {
            Check(false, "B8", "first position is byte-faithful");
        }
    }
    else
    {
        Check(false, "B6", "type tag is MeshData");
        Check(false, "B7", "vertex/index counts survive the binary round-trip");
        Check(false, "B8", "first position is byte-faithful");
    }

    // ---- G0-C 材质：PBR 参数 -> .mat YAML -> 读回 + 可改 -------------------
    Gate("G0-C  PBR params -> .mat YAML -> engine readback + editable");

    Material* material = static_cast<Material*>(om->Produce(TypeOf<Material>(), 0));
    Check(material != nullptr, "C1", "Material is a registered, producible Object");
    if (material == nullptr)
    {
        return 1;
    }
    om->AllocateAndAssignInstanceID(material);
    material->m_Shader = "StandardLit";
    material->m_BaseColorFactor = Vector3(0.2f, 0.4f, 0.8f);
    material->m_MetallicFactor = 0.35f;
    material->m_RoughnessFactor = 0.6f;

    const fs::path mat_path = root / "threejs_cube.material.mat";
    Object* mat_objects[1] = {material};
    const int64_t mat_ids[1] = {1};
    Check(am->WriteObjectsToYaml(mat_path, mat_objects, mat_ids, 1), "C2",
          "engine writes the .mat via WriteObjectsToYaml");
    Check(fs::exists(mat_path, ec), "C3", "and it is on disk");

    std::vector<std::pair<int64_t, Object*>> mat_readback;
    Check(am->ReadObjectsFromYaml(mat_path, mat_readback), "C4", "engine reads the .mat back");
    Check(mat_readback.size() == 1, "C5", "one material object");
    if (mat_readback.size() == 1)
    {
        Material* loaded = static_cast<Material*>(mat_readback[0].second);
        Check(std::string(loaded->GetTypeName()) == "Material", "C6", "type tag is Material");
        Check(loaded->GetShaderName() == "StandardLit", "C7", "shader resolves to StandardLit");
        Check(Near(loaded->m_BaseColorFactor.x, 0.2f) && Near(loaded->m_BaseColorFactor.y, 0.4f) &&
                  Near(loaded->m_BaseColorFactor.z, 0.8f),
              "C8", "glTF baseColorFactor round-trips");
        Check(Near(loaded->m_MetallicFactor, 0.35f) && Near(loaded->m_RoughnessFactor, 0.6f), "C9",
              "metallic / roughness round-trip");

        // three.js 里 `material.color.set(...)` 的资产侧等价物。
        loaded->m_BaseColorFactor = Vector3(0.9f, 0.1f, 0.1f);
        Check(Near(loaded->m_BaseColorFactor.x, 0.9f), "C10",
              "material params are writable after load (not a read-only snapshot)");
    }
    else
    {
        for (int i = 6; i <= 10; ++i)
        {
            Check(false, ("C" + std::to_string(i)).c_str(), "material readback assertion");
        }
    }

    // ---- G0-D 场景：对象图 -> .scene YAML -> 读回 + 引用不解体 -------------
    Gate("G0-D  scene graph -> .scene YAML -> engine readback");

    LevelRes* level = static_cast<LevelRes*>(om->Produce(TypeOf<LevelRes>(), 0));
    GameObject* go = static_cast<GameObject*>(om->Produce(TypeOf<GameObject>(), 0));
    Transform* transform = static_cast<Transform*>(om->Produce(TypeOf<Transform>(), 0));
    MeshFilter* filter = static_cast<MeshFilter*>(om->Produce(TypeOf<MeshFilter>(), 0));
    MeshRenderer* renderer = static_cast<MeshRenderer*>(om->Produce(TypeOf<MeshRenderer>(), 0));
    Check(level && go && transform && filter && renderer, "D1",
          "LevelRes / GameObject / Transform / MeshFilter / MeshRenderer all producible");
    if (!(level && go && transform && filter && renderer))
    {
        return 1;
    }
    om->AllocateAndAssignInstanceID(level);
    om->AllocateAndAssignInstanceID(go);
    om->AllocateAndAssignInstanceID(transform);
    om->AllocateAndAssignInstanceID(filter);
    om->AllocateAndAssignInstanceID(renderer);

    go->SetName("ThreeJsCube");
    go->addComponent(transform);
    go->addComponent(filter);
    go->addComponent(renderer);

    const std::string mesh_rel = mesh_zasset.generic_string();
    const std::string mat_rel = mat_path.generic_string();
    filter->SetSharedMeshPath(eastl::string(mesh_rel.c_str()));

    SubMeshRes sub_mesh;
    sub_mesh.m_MeshAsset = eastl::string(mesh_rel.c_str());
    renderer->SetSubMeshes({sub_mesh});
    renderer->SetSharedMaterialAssets({eastl::string(mat_rel.c_str())});
    go->SyncSerializedComponents();

    std::vector<Object*> graph {level, go, transform, filter, renderer};
    std::vector<int64_t> graph_ids {1, 2, 3, 4, 5};
    const fs::path scene_path = root / "threejs_cube.scene";
    Check(am->WriteObjectsToYaml(scene_path, graph.data(), graph_ids.data(), graph.size()), "D2",
          "engine writes a 5-object .scene via WriteObjectsToYaml");

    std::vector<std::pair<int64_t, Object*>> scene_readback;
    Check(am->ReadObjectsFromYaml(scene_path, scene_readback), "D3", "engine reads the .scene back");
    Check(scene_readback.size() == 5, "D4", "all 5 objects hydrated (flat sibling table)");
    if (scene_readback.size() == 5)
    {
        Check(std::string(scene_readback[0].second->GetTypeName()) == "LevelRes", "D5",
              "fileID 1 is the LevelRes header");
        Check(std::string(scene_readback[1].second->GetTypeName()) == "GameObject", "D6",
              "fileID 2 is the GameObject");
        Check(std::string(scene_readback[2].second->GetTypeName()) == "Transform", "D7",
              "Transform hydrated");
        Check(std::string(scene_readback[3].second->GetTypeName()) == "MeshFilter", "D8",
              "MeshFilter hydrated");
        Check(std::string(scene_readback[4].second->GetTypeName()) == "MeshRenderer", "D9",
              "MeshRenderer hydrated");

        MeshFilter* loaded_filter = static_cast<MeshFilter*>(scene_readback[3].second);
        MeshRenderer* loaded_renderer = static_cast<MeshRenderer*>(scene_readback[4].second);
        Check(loaded_filter->GetSharedMeshPath() == eastl::string(mesh_rel.c_str()), "D10",
              "mesh asset reference survives serialization");
        Check(!loaded_renderer->getSharedMaterialAssets().empty() &&
                  loaded_renderer->getSharedMaterialAssets()[0] == eastl::string(mat_rel.c_str()),
              "D11", "material asset reference survives serialization");
        Check(loaded_renderer->GetMaterialSlotCount() == 1, "D12",
              "one material slot (render input is complete)");
    }
    else
    {
        for (int i = 5; i <= 12; ++i)
        {
            Check(false, ("D" + std::to_string(i)).c_str(), "scene readback assertion");
        }
    }

    // ---- G0-E 逻辑：animate() 同构 + 运行时改材质参数 ----------------------
    Gate("G0-E  per-frame logic + runtime material edit");

    // 用一张全新的对象图，不复用挂了 MeshFilter / MeshRenderer 的那个 go
    // （它们的 Tick 会走渲染提交路径）。照 UnityParitySmokeTest.cpp:10904-10926
    // 的探针写法：new + InitializeRuntimeTypeInfo + AllocateAndAssignInstanceID，
    // 顺序不能反 —— Allocate 会把 m_InstanceID 归零。
    GameObject* tick_go = static_cast<GameObject*>(om->Produce(TypeOf<GameObject>(), 0));
    Transform* tick_transform = static_cast<Transform*>(om->Produce(TypeOf<Transform>(), 0));
    om->AllocateAndAssignInstanceID(tick_go);
    om->AllocateAndAssignInstanceID(tick_transform);
    tick_go->addComponent(tick_transform);
    tick_transform->PostLoadResource(tick_go);

    SpinProbe* probe = new SpinProbe(tick_transform);
    probe->InitializeRuntimeTypeInfo();
    om->AllocateAndAssignInstanceID(probe);
    tick_go->addComponent(probe);

    tick_transform->SetLocalPosition(Vector3(0.0f, 0.0f, 0.0f));
    Check(tick_go->IsActiveInHierarchy(), "E0", "the runtime object is active in hierarchy");

    // GameObject::Tick 在非播放态只放行 g_editorTickComponentTypes 白名单
    // (GameObject.cpp:24-34)。headless POC 里临时置播放态绕开白名单 ——
    // 照 ScriptComponentSmokeTest.cpp:1089-1090 的同一手法，跑完恢复。
    extern bool g_isPlaying;
    const bool was_playing = g_isPlaying;
    g_isPlaying = true;
    for (int i = 0; i < 3; ++i)
    {
        tick_go->Tick(0.5f);
    }
    g_isPlaying = was_playing;

    Check(probe->updates == 3, "E1", "Tick(dt) dispatched to the component 3 times");
    Check(Near(tick_transform->GetLocalPosition().x, 3.0f), "E2",
          "p.x += speed*dt accumulates (3 ticks x 2.0 x 0.5 = 3.0)");

    // BaseRenderer 有 per-slot 运行时 override，等价于 three.js 的
    // material.color —— 上一轮误判为「无运行时材质实例」，这里钉死。
    renderer->SetBaseColor(0, Vector4(0.25f, 0.5f, 0.75f, 1.0f));
    Check(Near(renderer->GetBaseColor(0).x, 0.25f) && Near(renderer->GetBaseColor(0).z, 0.75f), "E3",
          "renderer.SetBaseColor(slot) round-trips (runtime material instance)");

    // ---- 汇总 / Go-No-Go ---------------------------------------------------
    std::printf("\n=== Go / No-Go ===\n");
    std::printf("G0 数据通路（几何 / cook / 材质 / 场景 / 逻辑）: %s\n",
                g_Failures == 0 ? "PASS" : "FAIL");
    std::printf("    已登记语义差异：GltfMeshReader 把索引化几何展开成非索引三角形列表\n");
    std::printf("    (GltfMeshReader.cpp:339-389)，24 源顶点 / 36 索引 -> 36 Vertices；\n");
    std::printf("    转换器的逐位对拍必须按展开后的顶点数比对，不能按源顶点数。\n");
    std::printf("G1 渲染承载（DX12 离屏出像素）: 由外部 headless target\n");
    std::printf("   SpineGpuDx12RasterTest 证明；本门已确认渲染输入齐备（D12）。\n");
    std::printf("G2 全链路出画面（.scene -> MeshRenderer -> 相机 -> 一帧）: NO-GO / 未过闸门\n");
    std::printf("   仓库无 headless 设施：ZEditor.exe 是纯 GUI 且 -batchmode 不启动 RHI\n");
    std::printf("   (engine/Source/Editor/Main/Main.cpp:56-61,139-142)；\n");
    std::printf("   SpineGpuDx12RasterTest 只画 Spine 专用 shader，不是 .scene 全链路。\n");
    std::printf("   => 这是最大的未决断点，需 GUI 实跑或新建引擎侧 headless 渲染测试。\n");
    std::printf("\n%d checks, %d failures\n", g_Checks, g_Failures);
    std::printf("[smoke] artifacts: %s\n", root.string().c_str());

    return g_Failures == 0 ? 0 : 1;
}
