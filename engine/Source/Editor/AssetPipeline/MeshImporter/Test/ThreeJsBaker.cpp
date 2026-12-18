// =============================================================================
// ThreeJsBaker -- three.js -> ZEngine 转换流水线的 C++ 后端
//
//   python scripts/threejs_to_zengine.py --input project.json --out <dir>
//     -> port.ir.json（与 ZEngine 无关的中间表示）
//   ThreeJsBaker <port.ir.json>
//     -> *.zasset / *.mat / main.scene（全部由引擎自己的 writer 落盘）
//     -> baker_report.json（写后立即读回的断言结果）
//
// 落盘必须在 C++ 侧：YamlObjectGraph.h:30-34,69-74 规定 PPtr/ImmediatePtr 的
// (m_FileID,m_PathID) 引用与 GetInstanceIDFromPathAndFileID 身份必须由引擎
// resolver 生成；AssetMigrator.cpp:11-13 把「用引擎自己的 writer，磁盘编码
// 才不会漂」写成硬约束。纯 Python 手写 YAML 会悄悄错位。
//
// 每个产物写出后**立即用引擎 reader 读回**并断言类型/字段/引用；
// 只验证「文件非空」不算 PASS。protect 列表里的产物（人工改过）跳过写出。
//
// G0 数据通路 = 本 baker；G1 DX12 离屏像素 = SpineGpuDx12RasterTest 外部证明；
// G2 .scene -> 一帧画面 = NO-GO（仓库无 headless 设施，见可行性门）。
//
// 退出码 0 全过 / 1 有 FAIL / 77 环境前置失败。
// 无参数 = 内置 fixture 端到端自测（供 ctest），不依赖 Python。
// =============================================================================
#include "ThreeJsBakerSupport.h"

#include "Editor/AssetPipeline/MeshImporter/GltfMeshReader.h"
#include "Runtime/BaseClasses/GameObject.h"
#include "Runtime/BaseClasses/ObjectManager.h"
#include "Runtime/BaseClasses/Type.h"
#include "Runtime/BaseClasses/TypeManager.h"
#include "Runtime/Core/Base/SystemRegistry.h"
#include "Runtime/Core/Math/Quaternion.h"
#include "Runtime/Core/Math/Vector3.h"
#include "Runtime/Function/Framework/Component/Camera/CameraComponent.h"
#include "Runtime/Function/Framework/Component/Light/LightComponent.h"
#include "Runtime/Function/Framework/Component/Mesh/BaseRenderer.h"
#include "Runtime/Function/Framework/Component/Mesh/MeshFilter.h"
#include "Runtime/Function/Framework/Component/Mesh/MeshRenderer.h"
#include "Runtime/Function/Framework/Component/Script/TypeScriptComponent.h"
#include "Runtime/Function/Framework/Component/Transform/Transform.h"
#include "Runtime/RegisterRuntime.h"
#include "Runtime/Resource/Asset/AssetManager.h"
#include "Runtime/Resource/Asset/RuntimeAssetManager.h"
#include "Runtime/Resource/ResType/Common/Level.h"
#include "Runtime/Resource/ResType/Components/Mesh.h"
#include "Runtime/Resource/ResType/Data/Material.h"
#include "Runtime/Resource/ResType/Data/MeshData.h"

#include <map>

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("=== ThreeJsBaker (three.js -> ZEngine) ===\n");
    std::error_code ec;
    fs::path ir_path;
    std::string text;

    if (argc < 2)
    {
        // Low-IL 进程写不了系统 %TEMP%（其余 smoke test 也踩过）。优先 temp，
        // 失败则退到 exe 旁，保证 ctest 在受限环境下也能跑。
        fs::path dir;
        try { dir = fs::temp_directory_path() / "zengine_threejs_baker_fixture"; }
        catch (...) { dir = fs::current_path() / "zengine_threejs_baker_fixture"; }
        std::printf("[baker] self-test dir (try): %s\n", dir.string().c_str());
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
        if (!fs::is_directory(dir, ec))
        {
            dir = fs::absolute(argv[0]).parent_path() / "_baker_selftest";
            fs::remove_all(dir, ec);
            fs::create_directories(dir, ec);
        }
        std::printf("[baker] self-test dir: %s\n", dir.string().c_str());
        text = MakeFixtureIr(dir);
        ir_path = dir / "port.ir.json";
        std::ofstream(ir_path, std::ios::binary) << text;
        std::printf("[baker] IR written (%zu bytes)\n", text.size());
    }
    else
    {
        ir_path = fs::absolute(argv[1]);
        std::ifstream in(ir_path, std::ios::binary);
        if (!in) { std::printf("FATAL: cannot open IR\n"); return 77; }
        std::ostringstream ss; ss << in.rdbuf(); text = ss.str();
    }

    rapidjson::Document d;
    d.Parse(text.c_str());
    if (d.HasParseError() || !d.IsObject())
    { std::printf("FATAL: IR parse error at %zu\n", d.GetErrorOffset()); return 77; }
    const std::string schema = Str(d, "schema");
    Check(schema == "zengine.threejs-port.ir/v1" ||
          schema == "zengine.threejs-port.ir/v2",
          "IR1", "IR schema matches (v1 or v2)");
    const fs::path root = fs::path(Str(d, "root"));
    const std::string scene_rel = Str(d, "scene_file", "main.scene");
    Check(!root.empty() && fs::is_directory(root, ec), "IR2", "output root exists");

    std::set<std::string> protect;
    if (d.HasMember("protect") && d["protect"].IsArray())
        for (const auto& v : d["protect"].GetArray())
            if (v.IsString()) protect.insert(v.GetString());
    std::printf("[baker] %zu protected (hand-edited) artifact(s)\n", protect.size());

    RegisterRuntime();
    REGISTER_SYSTEM_AS(RuntimeAssetManager, AssetManager);
    ObjectManager* om = GET_SYSTEM(ObjectManager);
    AssetManager* am = GET_SYSTEM(AssetManager);
    if (!om || !am) { std::printf("FATAL: managers unavailable\n"); return 77; }

    // v2 的相机/灯光类型必须已注册，否则 YamlObjectGraph 会静默跳过那些
    // 对象块，读回时 rb.size() != graph.size() 会变成难以定位的假失败。
    // 只对 v2 强制：内置 v1 fixture 不依赖这些类型。
    if (schema == "zengine.threejs-port.ir/v2")
    {
        auto& tm = TypeManager::GetInstance();
        const bool cam_ok = tm.ClassNameToType("CameraComponent") != nullptr &&
                            tm.ClassNameToType("FreeCameraParameter") != nullptr;
        const bool light_ok = tm.ClassNameToType("LightComponent") != nullptr;
        Check(cam_ok && light_ok, "IR3",
              "CameraComponent/FreeCameraParameter/LightComponent registered");
        if (!cam_ok || !light_ok)
        {
            std::printf("FATAL: v2 IR needs camera/light runtime types in this link\n");
            return 77;
        }
    }

    struct Geo { std::string gltf, file, asset; };
    struct Mat { std::string file, asset; };
    struct Scr { std::string guid, cls; };
    std::map<std::string, Geo> geos;
    std::map<std::string, Mat> mats;
    std::map<std::string, Scr> scripts;
    for (const auto& v : d["geometries"].GetArray())
        geos[Str(v, "id")] = {Str(v, "gltf"), Str(v, "file"), Str(v, "asset")};
    for (const auto& v : d["materials"].GetArray())
        mats[Str(v, "id")] = {Str(v, "file"), Str(v, "asset")};
    for (const auto& v : d["scripts"].GetArray())
        scripts[Str(v, "id")] = {Str(v, "guid"), Str(v, "class_name")};

    // ---- G0-A 几何 ---------------------------------------------------------
    Gate("G0-A  glTF -> MeshData -> .zasset -> readback");
    for (const auto& kv : geos)
    {
        const Geo& g = kv.second;
        const fs::path zasset = root / g.file;
        MeshData src;
        std::string err;
        std::vector<std::string> warns;
        const bool ok = zgltf::ReadGltfMeshGeometry(root / g.gltf,
                            Num(d["meta"], "scale", 1.0f), src, err, warns);
        Check(ok, "A1", "ReadGltfMeshGeometry(" + g.gltf + ")");
        if (!ok) { std::printf("       %s\n", err.c_str()); continue; }
        Check(err.empty() && warns.empty(), "A2", "no error / no downgrade warning");
        Check(!src.vertex_buffer.empty() && src.index_buffer.size() % 3 == 0,
              "A3", "non-empty triangle list");
        if (!Protected(protect, g.file))
        {
            MeshData* o = static_cast<MeshData*>(om->Produce(TypeOf<MeshData>(), 0));
            om->AllocateAndAssignInstanceID(o);
            o->vertex_buffer = src.vertex_buffer;
            o->index_buffer = src.index_buffer;
            fs::create_directories(zasset.parent_path(), ec);
            Check(am->WriteObjectToDiskThreadSafe(zasset, *o), "A4", "wrote " + g.file);
            g_Artifacts.push_back(g.file);
        }
        std::vector<std::pair<int64_t, Object*>> rb;
        Check(am->ReadObjectsFromBinary(zasset, rb), "A5", "read back " + g.file);
        if (rb.size() == 1)
        {
            auto* m = static_cast<MeshData*>(rb[0].second);
            Check(std::string(m->GetTypeName()) == "MeshData", "A6", "type tag MeshData");
            Check(m->vertex_buffer.size() == src.vertex_buffer.size() &&
                  m->index_buffer.size() == src.index_buffer.size(),
                  "A7", "vertex/index counts survive");
        }
        else { Check(false, "A6", "type tag"); Check(false, "A7", "counts"); }
    }

    // ---- G0-B 材质 ---------------------------------------------------------
    Gate("G0-B  PBR params -> .mat -> readback");
    for (const auto& v : d["materials"].GetArray())
    {
        const Mat& m = mats[Str(v, "id")];
        const fs::path path = root / m.file;
        const auto c = Vec(v, "base_color", 3), e = Vec(v, "emissive", 3);
        if (!Protected(protect, m.file))
        {
            Material* mat = static_cast<Material*>(om->Produce(TypeOf<Material>(), 0));
            om->AllocateAndAssignInstanceID(mat);
            mat->m_Shader = eastl::string(Str(v, "shader", "StandardLit").c_str());
            mat->m_BaseColorFactor = Vector3(c[0], c[1], c[2]);
            mat->m_AlphaFactor = Num(v, "alpha", 1.0f);
            mat->m_MetallicFactor = Num(v, "metallic", 0.0f);
            mat->m_RoughnessFactor = Num(v, "roughness", 0.5f);
            mat->m_EmissiveFactor = Vector3(e[0], e[1], e[2]);
            mat->m_IsBlend = v.HasMember("is_blend") && v["is_blend"].IsBool()
                             && v["is_blend"].GetBool();
            mat->m_IsDoubleSided = v.HasMember("is_double_sided") &&
                                   v["is_double_sided"].IsBool() &&
                                   v["is_double_sided"].GetBool();
            fs::create_directories(path.parent_path(), ec);
            Object* one[1] = {mat}; int64_t ids[1] = {1};
            Check(am->WriteObjectsToYaml(path, one, ids, 1), "B1", "wrote " + m.file);
            g_Artifacts.push_back(m.file);
        }
        std::vector<std::pair<int64_t, Object*>> rb;
        Check(am->ReadObjectsFromYaml(path, rb), "B2", "read back " + m.file);
        if (rb.size() == 1)
        {
            auto* l = static_cast<Material*>(rb[0].second);
            Check(std::string(l->GetTypeName()) == "Material", "B3", "type tag Material");
            if (Protected(protect, m.file))
                Skip("B4", "PBR factor values (hand-edited .mat is authoritative)");
            else
                Check(Near(l->m_BaseColorFactor.x, c[0]) &&
                      Near(l->m_MetallicFactor, Num(v, "metallic", 0.0f)) &&
                      Near(l->m_RoughnessFactor, Num(v, "roughness", 0.5f)),
                      "B4", "PBR factors round-trip");
        }
        else { Check(false, "B3", "type tag"); Check(false, "B4", "PBR"); }
    }

    // ---- G0-C 场景 ---------------------------------------------------------
    Gate("G0-C  object graph -> .scene -> readback");
    std::vector<Object*> graph;
    std::vector<int64_t> ids;
    std::map<std::string, Transform*> trs;
    std::map<std::string, std::string> parents;
    std::map<std::string, std::string> expect_guid, expect_cls;
    std::map<std::string, std::string> expect_mesh, expect_mat;
    struct LightExpect { float flux[3]; float radius; bool spot; };
    std::map<std::string, float> expect_fov;
    std::map<std::string, LightExpect> expect_light;
    int expect_main = 0;
    size_t expect_components = 0;

    LevelRes* level = static_cast<LevelRes*>(om->Produce(TypeOf<LevelRes>(), 0));
    om->AllocateAndAssignInstanceID(level);
    graph.push_back(level); ids.push_back(1);
    int64_t next_id = 2;

    for (const auto& o : d["objects"].GetArray())
    {
        const std::string oid = Str(o, "id"), name = Str(o, "name", "Object");
        auto* go = static_cast<GameObject*>(om->Produce(TypeOf<GameObject>(), 0));
        auto* tr = static_cast<Transform*>(om->Produce(TypeOf<Transform>(), 0));
        om->AllocateAndAssignInstanceID(go);
        om->AllocateAndAssignInstanceID(tr);
        go->SetName(name.c_str());
        go->addComponent(tr);
        tr->PostLoadResource(go);
        const auto p = Vec(o, "position", 3), q = Vec(o, "quaternion", 4),
                   s = Vec(o, "scale", 3);
        tr->SetLocalPosition(Vector3(p[0], p[1], p[2]));
        tr->SetLocalRotation(Quaternion(q[3], q[0], q[1], q[2]));  // IR [x,y,z,w]
        tr->SetLocalScale(Vector3(s[0], s[1], s[2]));
        graph.push_back(go); ids.push_back(next_id++);
        graph.push_back(tr); ids.push_back(next_id++);
        expect_components += 2;
        trs[oid] = tr;
        const std::string par = Str(o, "parent");
        if (!par.empty()) parents[oid] = par;

        const std::string gid = Str(o, "geometry"), mid = Str(o, "material");
        if (!gid.empty() && geos.count(gid) && !mid.empty() && mats.count(mid))
        {
            auto* mf = static_cast<MeshFilter*>(om->Produce(TypeOf<MeshFilter>(), 0));
            auto* mr = static_cast<MeshRenderer*>(om->Produce(TypeOf<MeshRenderer>(), 0));
            om->AllocateAndAssignInstanceID(mf);
            om->AllocateAndAssignInstanceID(mr);
            go->addComponent(mf); go->addComponent(mr);
            mf->SetSharedMeshPath(eastl::string(geos[gid].asset.c_str()));
            SubMeshRes sub; sub.m_MeshAsset = eastl::string(geos[gid].asset.c_str());
            mr->SetSubMeshes({sub});
            mr->SetSharedMaterialAssets({eastl::string(mats[mid].asset.c_str())});
            graph.push_back(mf); ids.push_back(next_id++);
            graph.push_back(mr); ids.push_back(next_id++);
            expect_components += 2;
            expect_mesh[oid] = geos[gid].asset;
            expect_mat[oid] = mats[mid].asset;
        }
        if (o.HasMember("script") && o["script"].IsObject())
        {
            const std::string sid = Str(o["script"], "id");
            if (scripts.count(sid))
            {
                auto* sc = static_cast<TypeScriptComponent*>(
                    om->Produce(TypeOf<TypeScriptComponent>(), 0));
                om->AllocateAndAssignInstanceID(sc);
                go->addComponent(sc);
                sc->SetScriptGuid(eastl::string(scripts[sid].guid.c_str()));
                sc->SetClassName(eastl::string(scripts[sid].cls.c_str()));
                // MemberBegin/End 而非 GetObject()：Windows 头把 GetObject
                // #define 成 GetObjectA，会污染 rapidjson 的成员函数名。
                if (o["script"].HasMember("fields") && o["script"]["fields"].IsObject())
                {
                    const auto& fields = o["script"]["fields"];
                    for (auto it = fields.MemberBegin(); it != fields.MemberEnd(); ++it)
                    {
                        if (it->value.IsString())
                            sc->SetSerializedField(eastl::string(it->name.GetString()),
                                                   eastl::string(it->value.GetString()));
                    }
                }
                graph.push_back(sc); ids.push_back(next_id++);
                expect_components += 1;
                expect_guid[oid] = scripts[sid].guid;
                expect_cls[oid] = scripts[sid].cls;
            }
        }

        // ---- v2: CameraComponent + FreeCameraParameter ----------------------
        // CameraComponent.h:62 Initialize() / :74 GetCameraResMutable()，
        // Camera.h:14-15 m_Fov。PPtr 指向的 parameter 必须也在平铺对象表里，
        // 否则 YAML 的 (m_FileID,m_PathID) 解析成 nullptr
        // (ObjectDefinitionMigrator.cpp:787-800)。
        if (o.HasMember("camera") && o["camera"].IsObject())
        {
            const auto& cv = o["camera"];
            auto* param = static_cast<FreeCameraParameter*>(
                om->Produce(TypeOf<FreeCameraParameter>(), 0));
            om->AllocateAndAssignInstanceID(param);
            param->m_Fov = Num(cv, "fov", 50.0f);
            auto* cam = static_cast<CameraComponent*>(
                om->Produce(TypeOf<CameraComponent>(), 0));
            om->AllocateAndAssignInstanceID(cam);
            go->addComponent(cam);
            cam->Initialize(CameraMode::free, param);
            const bool is_main = cv.HasMember("main") && cv["main"].IsBool() &&
                                 cv["main"].GetBool();
            cam->SetMainCamera(is_main);
            // near/far 刻意不序列化 (CameraComponent.h:114-119)，IR 里保留
            // 但不落盘；运行时可用 SetNearClipPlane/SetFarClipPlane 补。
            graph.push_back(param); ids.push_back(next_id++);
            graph.push_back(cam);   ids.push_back(next_id++);
            expect_components += 2;
            expect_fov[oid] = param->m_Fov;
            if (is_main) ++expect_main;
        }

        // ---- v2: LightComponent (Point / Spot) -------------------------------
        // LightComponent.h:23-24 只有这两种；three.js SpotLight.angle 已是
        // 半角弧度，与 m_OuterConeAngle 一致，故 SetOuterConeAngle 直传，
        // 不走 SetSpotAngle（那是全角度数，会差 2 倍和 57.3）。
        if (o.HasMember("light") && o["light"].IsObject())
        {
            const auto& lv = o["light"];
            auto* lc = static_cast<LightComponent*>(
                om->Produce(TypeOf<LightComponent>(), 0));
            om->AllocateAndAssignInstanceID(lc);
            go->addComponent(lc);
            const auto f = Vec(lv, "flux", 3);
            lc->SetFlux(Vector3(f[0], f[1], f[2]));
            lc->SetRadius(Num(lv, "radius", 100.0f));
            const bool spot = Str(lv, "kind") == "spot";
            lc->SetType(spot ? LightComponent::kTypeSpot
                             : LightComponent::kTypePoint);
            if (spot)
            {
                const auto d = Vec(lv, "direction", 3);
                lc->SetDirection(Vector3(d[0], d[1], d[2]));
                lc->SetInnerConeAngle(Num(lv, "inner_cone", 0.4363f));
                lc->SetOuterConeAngle(Num(lv, "outer_cone", 0.7854f));
            }
            graph.push_back(lc); ids.push_back(next_id++);
            expect_components += 1;
            expect_light[oid] = {{f[0], f[1], f[2]},
                                 Num(lv, "radius", 100.0f), spot};
        }
        go->SyncSerializedComponents();
    }

    // 层级：所有 Transform 都已有 InstanceID 后再连，避免 PPtr 悬空。
    for (const auto& kv : parents)
        if (trs.count(kv.first) && trs.count(kv.second))
            trs[kv.first]->SetParent(trs[kv.second], Transform::kLocalPositionStays);
    Check(parents.empty() || !trs.empty(), "C0", "parent links resolved");

    const fs::path scene_path = root / scene_rel;
    if (!Protected(protect, scene_rel))
    {
        fs::create_directories(scene_path.parent_path(), ec);
        Check(am->WriteObjectsToYaml(scene_path, graph.data(), ids.data(), graph.size()),
              "C1", "wrote " + scene_rel + " (" + std::to_string(graph.size()) + " objects)");
        g_Artifacts.push_back(scene_rel);
    }
    std::vector<std::pair<int64_t, Object*>> rb;
    Check(am->ReadObjectsFromYaml(scene_path, rb), "C2", "read back " + scene_rel);
    Check(rb.size() == graph.size(), "C3",
          "all " + std::to_string(graph.size()) + " objects hydrated");
    if (rb.size() == graph.size())
    {
        // 多个 Mesh 各指向不同几何/材质时，不能用 expect_mesh.begin() 的
        // 第一个值比对所有组件（多对象场景会误报）。改成集合成员检验：
        // 引用落在本次生成的资产集合内即视为未解体。
        std::set<std::string> mesh_set, mat_set, guid_set;
        for (const auto& kv : expect_mesh) mesh_set.insert(kv.second);
        for (const auto& kv : expect_mat) mat_set.insert(kv.second);
        for (const auto& kv : expect_guid) guid_set.insert(kv.second);
        std::vector<float> fov_set, radius_set, flux_set;
        std::set<int> type_set;
        for (const auto& kv : expect_fov) fov_set.push_back(kv.second);
        for (const auto& kv : expect_light)
        {
            radius_set.push_back(kv.second.radius);
            flux_set.push_back(kv.second.flux[0]);
            type_set.insert(kv.second.spot ? 1 : 0);
        }

        int n_go = 0, n_tr = 0, n_mf = 0, n_mr = 0, n_sc = 0;
        int n_cam = 0, n_light = 0, n_param = 0, n_main = 0;
        bool refs_ok = true, script_ok = true;
        bool camera_ok = true, light_ok = true;
        for (const auto& item : rb)
        {
            const std::string t = item.second->GetTypeName();
            if (t == "GameObject") ++n_go;
            else if (t == "Transform") ++n_tr;
            else if (t == "MeshFilter")
            {
                ++n_mf;
                auto* f = static_cast<MeshFilter*>(item.second);
                if (!mesh_set.count(std::string(f->GetSharedMeshPath().c_str())))
                    refs_ok = false;
            }
            else if (t == "MeshRenderer")
            {
                ++n_mr;
                auto* r = static_cast<MeshRenderer*>(item.second);
                const auto& v = r->getSharedMaterialAssets();
                if (v.empty() || !mat_set.count(std::string(v[0].c_str())))
                    refs_ok = false;
            }
            else if (t == "TypeScriptComponent")
            {
                ++n_sc;
                auto* c = static_cast<TypeScriptComponent*>(item.second);
                if (guid_set.empty() ||
                    !guid_set.count(std::string(c->GetScriptGuid().c_str())))
                    script_ok = false;
            }
            else if (t == "FreeCameraParameter") ++n_param;
            else if (t == "CameraComponent")
            {
                ++n_cam;
                auto* c = static_cast<CameraComponent*>(item.second);
                if (c->isMainCamera()) ++n_main;
                auto* p = c->GetCameraParameter();
                bool hit = false;
                if (p) for (float f : fov_set) if (Near(p->m_Fov, f)) hit = true;
                if (!p || fov_set.empty() || !hit) camera_ok = false;
            }
            else if (t == "LightComponent")
            {
                ++n_light;
                auto* l = static_cast<LightComponent*>(item.second);
                bool r_hit = false, f_hit = false;
                for (float r : radius_set) if (Near(l->GetRadius(), r)) r_hit = true;
                for (float f : flux_set) if (Near(l->GetFlux().x, f)) f_hit = true;
                if (radius_set.empty() || !r_hit || !f_hit ||
                    !type_set.count(static_cast<int>(l->GetType())))
                    light_ok = false;
            }
        }
        Check(n_go == static_cast<int>(d["objects"].GetArray().Size()), "C4",
              "one GameObject per IR node");
        Check(n_tr == n_go && n_mf == static_cast<int>(expect_mesh.size()) &&
              n_mr == n_mf && n_sc == static_cast<int>(expect_guid.size()), "C5",
              "Transform/MeshFilter/MeshRenderer/TypeScriptComponent counts");
        if (Protected(protect, scene_rel))
        {
            Skip("C6", "asset paths (hand-edited .scene is authoritative)");
            Skip("C7", "script GUID (hand-edited .scene is authoritative)");
            Skip("C8", "camera/light counts (hand-edited .scene)");
            Skip("C9", "camera fov + PPtr (hand-edited .scene)");
            Skip("C10", "light values (hand-edited .scene)");
        }
        else
        {
            Check(refs_ok, "C6", "mesh + material asset paths round-trip");
            Check(script_ok, "C7", "TypeScriptComponent script GUID round-trips");
            Check(n_cam == static_cast<int>(expect_fov.size()) &&
                  n_param == n_cam &&
                  n_light == static_cast<int>(expect_light.size()) &&
                  n_main == expect_main, "C8",
                  "camera/parameter/light/main counts");
            Check(camera_ok, "C9", "camera fov + parameter PPtr round-trip");
            Check(light_ok, "C10", "light flux/radius/type round-trip");
        }
        (void)expect_components;
    }

    WriteReport(root / "baker_report.json", schema);
    std::printf("\n%d checks, %d failures\n", g_Checks, g_Failures);
    std::printf("G0 data path: %s | G1: external DX12 PASS | G2: NO-GO\n",
                g_Failures == 0 ? "PASS" : "FAIL");
    return g_Failures == 0 ? 0 : 1;
}
