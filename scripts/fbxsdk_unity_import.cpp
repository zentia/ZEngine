/* Autodesk FBX SDK importer, mirroring Unity's ModelImporter (UnityFBX.cpp).
 *
 * Built for Linux x86-64 (the only FBX SDK binary available) and run under
 * qemu-x86_64-static on this arm64 host. Emits the same JSON shapes that
 * scripts/import_unity_fbx.py consumes, but with a CONSISTENT scene-level
 * conversion -- exactly what Unity does with its FBX SDK:
 *
 *   FbxSystemUnit::cm.ConvertScene / FbxSystemUnit(sceneScaleFactor).ConvertScene
 *   FbxAxisSystem(eYAxis, eParityOdd, eRightHanded).ConvertScene(scene)
 *   (bakeAxisConversion=0 branch of UnityFBX.cpp; useFileScale=1 -> *0.01)
 *
 * Unlike ufbx's target_axes (which bakes animation curves but not
 * geometry_to_bone), ConvertScene rewrites nodes, geometry, skin clusters and
 * animation curves together, so model and animation FBX files end up in one
 * coordinate system without any runtime retargeting.
 */
#include <fbxsdk.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

static void jstr(const char* s)
{
    putchar('"');
    for (const char* p = s; *p; ++p)
    {
        char c = *p;
        if (c == '"' || c == '\\') putchar('\\');
        putchar(c);
    }
    putchar('"');
}

static void vec3(const FbxVector4& v)
{
    double a = std::isfinite(v[0]) ? v[0] : 0.0;
    double b = std::isfinite(v[1]) ? v[1] : 0.0;
    double c = std::isfinite(v[2]) ? v[2] : 0.0;
    printf("[%.7f,%.7f,%.7f]", a, b, c);
}
static void quat(const FbxQuaternion& q)
{
    // FbxAnimEvaluator can return a NaN quaternion for a degenerate/invalid
    // local transform; fall back to identity so the output stays valid JSON.
    if (!std::isfinite(q[0]) || !std::isfinite(q[1]) || !std::isfinite(q[2]) || !std::isfinite(q[3]))
        printf("[0.0,0.0,0.0,1.0]");
    else
        printf("[%.7f,%.7f,%.7f,%.7f]", q[0], q[1], q[2], q[3]);
}

static void mat4(const FbxAMatrix& m)
{
    printf("[");
    for (int r = 0; r < 4; ++r)
    {
        if (r) printf(",");
        for (int c = 0; c < 4; ++c)
        {
            if (c) printf(",");
            printf("%.7f", m[c][r]);
        }
    }
    printf("]");
}

static std::vector<FbxNode*> g_nodes;
static int node_index(FbxNode* n)
{
    if (!n) return -1;
    for (size_t i = 0; i < g_nodes.size(); ++i)
        if (g_nodes[i] == n) return (int)i;
    return -1;
}

static void collect_nodes(FbxNode* n)
{
    g_nodes.push_back(n);
    for (int i = 0; i < n->GetChildCount(); ++i) collect_nodes(n->GetChild(i));
}

static void normalize_scene(FbxScene* scene)
{
    // UnityFBX.cpp: force cm then convert back without scale compensation.
    const float sceneScaleFactor = (float)scene->GetGlobalSettings().GetSystemUnit().GetScaleFactor();
    if (sceneScaleFactor != 1.0)
    {
        FbxSystemUnit::cm.ConvertScene(scene);
        FbxSystemUnit::ConversionOptions options;
        options.mConvertRrsNodes = false;
        FbxSystemUnit(sceneScaleFactor).ConvertScene(scene, options);
    }
    // bakeAxisConversion=0 branch: Y-up, -Z forward (parity odd), right handed.
    FbxAxisSystem unityAxisSystem(FbxAxisSystem::eYAxis, FbxAxisSystem::eParityOdd,
                                  FbxAxisSystem::eRightHanded);
    if (scene->GetGlobalSettings().GetAxisSystem() != unityAxisSystem)
        unityAxisSystem.ConvertScene(scene);
}

static FbxMesh* pick_mesh(FbxScene* scene)
{
    (void)scene;
    FbxMesh* best = nullptr;
    for (FbxNode* n : g_nodes)
    {
        FbxMesh* m = n->GetMesh();
        if (m) { FbxNodeAttribute* a=n->GetNodeAttribute(); fprintf(stderr, "mesh node=%s cp=%d poly=%d attrType=%d typeName=%s deformers=%d\n", n->GetName(), m->GetControlPointsCount(), m->GetPolygonCount(), a?(int)a->GetAttributeType():-1, a?a->GetTypeName():"?", m->GetDeformerCount()); }
        if (m && (!best || m->GetControlPointsCount() > best->GetControlPointsCount())) best = m;
    }
    return best;
}

static void export_model(FbxScene* scene, const char* out_path)
{
    FILE* f = fopen(out_path, "w");
    if (!f) { fprintf(stderr, "cannot write %s\n", out_path); return; }
    // Temporarily redirect stdout to file.
    int saved = dup(1);
    dup2(fileno(f), 1);

    printf("{\"skeleton\":[");
    for (size_t i = 0; i < g_nodes.size(); ++i)
    {
        FbxNode* n = g_nodes[i];
        if (i) printf(",");
        printf("{\"name\":"); jstr(n->GetName());
        printf(",\"parent\":%d,\"t\":", node_index(n->GetParent())); vec3(n->LclTranslation.Get());
        FbxQuaternion q; q.ComposeSphericalXYZ(n->LclRotation.Get());
        printf(",\"r\":"); quat(q);
        printf(",\"s\":"); vec3(n->LclScaling.Get());
        printf(",\"world\":"); mat4(scene->GetAnimationEvaluator()->GetNodeGlobalTransform(n));
        printf("}");
    }
    printf("],");

    FbxMesh* mesh = pick_mesh(scene);
    printf("\"vertices\":[");
    if (mesh)
    {
        const int nv = mesh->GetControlPointsCount();
        FbxVector4* cp = mesh->GetControlPoints();
        FbxLayerElementArrayTemplate<FbxVector2>* uvArr = nullptr;
        FbxLayerElementArrayTemplate<FbxVector4>* normArr = nullptr;
        FbxLayerElementUV* uvEl = mesh->GetElementUV(0);
        FbxLayerElementNormal* normEl = mesh->GetElementNormal(0);
        if (uvEl) uvArr = &uvEl->GetDirectArray();
        if (normEl) normArr = &normEl->GetDirectArray();
        const int polys = mesh->GetPolygonCount();
        int* polyVerts = mesh->GetPolygonVertices();
        // Expand to per-index vertices, like Unity's mesh import (handles UV seams).
        std::vector<int> idx;
        for (int p = 0; p < polys; ++p)
        {
            const int sz = mesh->GetPolygonSize(p);
            const int beg = mesh->GetPolygonVertexIndex(p);
            for (int j = 1; j + 1 < sz; ++j)
            {
                idx.push_back(beg); idx.push_back(beg + j); idx.push_back(beg + j + 1);
            }
        }
        // Emit one vertex per index (Unity-style expanded vertex buffer).
        int k = 0;
        for (size_t j = 0; j < idx.size(); ++j)
        {
            if (j) printf(",");
            int vi = idx[j];
            int cpi = polyVerts[vi];
            FbxVector4 p = cp[cpi];
            FbxVector4 nn(0, 0, 1);
            if (normArr && vi < normArr->GetCount()) nn = (*normArr)[vi];
            FbxVector2 uv(0, 0);
            if (uvArr && vi < uvArr->GetCount()) uv = (*uvArr)[vi];
            printf("[%.7f,%.7f,%.7f,%.7f,%.7f,%.7f,0,0,0,%.7f,%.7f]",
                   p[0], p[1], p[2], nn[0], nn[1], nn[2], uv[0], uv[1]);
        }
        printf("],\"indices\":[");
        for (size_t j = 0; j < idx.size(); ++j)
        {
            if (j) printf(",");
            printf("%zu", j);
        }
        printf("],");

        // Skin clusters -> Unity Mesh.bindposes & BoneWeight.
        // Collect skin clusters from EVERY mesh node: the main LOD mesh has a
        // valid skin deformer even when its control points are empty in this
        // SDK version; the link/transform matrices are still authoritative.
        std::vector<FbxCluster*> clusters;
        for (FbxNode* nd : g_nodes)
        {
            FbxMesh* mm = nd->GetMesh();
            if (!mm) continue;
            for (int d = 0; d < mm->GetDeformerCount(FbxDeformer::eSkin); ++d)
            {
                FbxSkin* skin = (FbxSkin*)mm->GetDeformer(d, FbxDeformer::eSkin);
                for (int c = 0; c < skin->GetClusterCount(); ++c)
                    clusters.push_back(skin->GetCluster(c));
            }
        }
        printf("\"clusters\":[");
        for (size_t i = 0; i < clusters.size(); ++i)
        {
            FbxCluster* c = clusters[i];
            if (i) printf(",");
            FbxAMatrix meshX, boneX, bindpose;
            c->GetTransformMatrix(meshX);
            c->GetTransformLinkMatrix(boneX);
            bindpose = boneX.Inverse() * meshX;   // Unity Mesh.bindposes
            printf("{\"bone\":%d,\"bindpose\":", node_index(c->GetLink()));
            mat4(bindpose);
            printf(",\"name\":");
            jstr(c->GetLink() ? c->GetLink()->GetName() : "");
            printf("}");
        }
        printf("],\"weights\":[");
        // Build (cluster, weight) list per control point, then expand by index.
        std::vector<std::vector<std::pair<int, double>>> cw(nv);
        for (size_t ci = 0; ci < clusters.size(); ++ci)
        {
            FbxCluster* c = clusters[ci];
            int* ids = c->GetControlPointIndices();
            double* ws = c->GetControlPointWeights();
            for (int w = 0; w < c->GetControlPointIndicesCount(); ++w)
                if (ids[w] >= 0 && ids[w] < nv) cw[ids[w]].push_back({(int)ci, ws[w]});
        }
        for (size_t j = 0; j < idx.size(); ++j)
        {
            if (j) printf(",");
            int cpi = polyVerts[idx[j]];
            auto& v = cw[cpi];
            double sum = 0;
            for (auto& p : v) sum += p.second;
            if (sum <= 0) sum = 1;
            printf("[");
            for (int k2 = 0; k2 < 4; ++k2)
            {
                if (k2) printf(",");
                if (k2 < (int)v.size())
                    printf("[%d,%.7f]", v[k2].first, v[k2].second / sum);
                else printf("[0,0.0]");
            }
            printf("]");
        }
        printf("]}\n");
    }
    else printf("\"vertices\":[],\"indices\":[],\"clusters\":[],\"weights\":[]}\n");

    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    fclose(f);
}

static void export_anim(FbxScene* scene, const char* out_path)
{
    FbxAnimStack* stack = scene->GetSrcObject<FbxAnimStack>(0);
    FILE* f = fopen(out_path, "w");
    if (!f || !stack) { fprintf(stderr, "no anim stack / cannot write %s\n", out_path); return; }
    int saved = dup(1);
    dup2(fileno(f), 1);

    // FbxAnimEvaluator reads the scene's current animation stack; without
    // this, GetNodeLocalTransform returns an all-zero matrix.
    scene->SetCurrentAnimationStack(stack);
    FbxTimeSpan span = stack->GetLocalTimeSpan();
    if (getenv("FBXSDK_DIAG"))
    {
        fprintf(stderr, "stack=%s layers=%d cur=%s spans=%lld..%lld\n",
                stack->GetName(), stack->GetMemberCount<FbxAnimLayer>(),
                scene->GetCurrentAnimationStack() ? scene->GetCurrentAnimationStack()->GetName() : "null",
                (long long)span.GetStart().GetFrameCount(FbxTime::eFrames30),
                (long long)span.GetStop().GetFrameCount(FbxTime::eFrames30));
        for (int l = 0; l < stack->GetMemberCount<FbxAnimLayer>(); ++l)
        {
            FbxAnimLayer* layer = stack->GetMember<FbxAnimLayer>(l);
            fprintf(stderr, "layer %d name=%s curveNodes=%d\n", l, layer->GetName(),
                    layer->GetMemberCount<FbxAnimCurveNode>());
            if (g_nodes.size() > 1)
            {
                FbxNode* nd = g_nodes[1];
                FbxAnimCurveNode* cn = nd->LclRotation.GetCurveNode(layer);
                FbxAnimCurve* c = cn ? cn->GetCurve(0) : nullptr;
                fprintf(stderr, "  node=%s curveNode=%p curve=%p keys=%d\n", nd->GetName(),
                        (void*)cn, (void*)c, c ? c->KeyGetCount() : -1);
            }
        }
    }
    const double fps = 30.0;
    FbxLongLong start = span.GetStart().GetFrameCount(FbxTime::eFrames30);
    FbxLongLong stop = span.GetStop().GetFrameCount(FbxTime::eFrames30);
    int frames = (int)(stop - start) + 1;
    if (frames < 1) frames = 1;

    printf("{\"name\":"); jstr(stack->GetName());
    printf(",\"fps\":30,\"duration\":%.7f,\"frames\":%d,\"nodes\":[", (double)frames / fps, frames);
    const int n = (int)g_nodes.size();
    for (int i = 0; i < n; ++i)
    {
        if (i) printf(",");
        jstr(g_nodes[i]->GetName());
    }
    printf("],\"parents\":[");
    for (int i = 0; i < n; ++i)
    {
        if (i) printf(",");
        printf("%d", node_index(g_nodes[i]->GetParent()));
    }
    printf("],\"rests\":[");
    for (int i = 0; i < n; ++i)
    {
        if (i) printf(",");
        FbxNode* nd = g_nodes[i];
        FbxQuaternion q; q.ComposeSphericalXYZ(nd->LclRotation.Get());
        printf("{\"t\":"); vec3(nd->LclTranslation.Get());
        printf(",\"r\":"); quat(q);
        printf(",\"s\":"); vec3(nd->LclScaling.Get());
        printf("}");
    }
    printf("],\"tracks\":[");
    FbxAnimEvaluator* ev = scene->GetAnimationEvaluator();
    for (int i = 0; i < n; ++i)
    {
        if (i) printf(",");
        FbxNode* nd = g_nodes[i];
        printf("{\"node\":%d,\"r\":[", i);
        for (int fr = 0; fr < frames; ++fr)
        {
            if (fr) printf(",");
            FbxTime t; t.SetFrame(start + fr, FbxTime::eFrames30);
            FbxAMatrix m = ev->GetNodeLocalTransform(nd, t);
            FbxQuaternion q = m.GetQ();
            quat(q);
        }
        printf("],\"t\":[");
        for (int fr = 0; fr < frames; ++fr)
        {
            if (fr) printf(",");
            FbxTime t; t.SetFrame(start + fr, FbxTime::eFrames30);
            FbxAMatrix m = ev->GetNodeLocalTransform(nd, t);
            vec3(m.GetT());
        }
        printf("],\"s\":[");
        for (int fr = 0; fr < frames; ++fr)
        {
            if (fr) printf(",");
            FbxTime t; t.SetFrame(start + fr, FbxTime::eFrames30);
            FbxAMatrix m = ev->GetNodeLocalTransform(nd, t);
            vec3(m.GetS());
        }
        printf("]}");
    }
    printf("]}\n");
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    fclose(f);
}

int main(int argc, char** argv)
{
    if (argc < 4) { fprintf(stderr, "usage: fbxsdk_unity_import model|anim <fbx> <out.json>\n"); return 2; }
    FbxManager* mgr = FbxManager::Create();
    FbxIOSettings* ios = FbxIOSettings::Create(mgr, IOSROOT);
    mgr->SetIOSettings(ios);
    FbxImporter* imp = FbxImporter::Create(mgr, "");
    if (!imp->Initialize(argv[2], -1, mgr->GetIOSettings()))
    { fprintf(stderr, "init: %s\n", imp->GetStatus().GetErrorString()); return 1; }
    FbxScene* scene = FbxScene::Create(mgr, "scene");
    if (!imp->Import(scene)) { fprintf(stderr, "import failed\n"); return 1; }
    imp->Destroy();

    if (!getenv("FBXSDK_NO_NORMALIZE")) normalize_scene(scene);
    for (int i = 0; i < scene->GetGeometryCount(); ++i)
    {
        FbxGeometry* g = scene->GetGeometry(i);
        if (!g) continue;
        FbxMesh* mm = g->Is<FbxMesh>() ? (FbxMesh*)g : nullptr;
        fprintf(stderr, "geom %d type=%s cp=%d poly=%d\n", i,
                g->GetName(), mm ? mm->GetControlPointsCount() : -1,
                mm ? mm->GetPolygonCount() : -1);
    }
    collect_nodes(scene->GetRootNode());
    // Remove the implicit FBX root node from the exported hierarchy (Unity
    // strips it; preserveHierarchy=0).
    if (!g_nodes.empty() && g_nodes[0] == scene->GetRootNode())
        g_nodes.erase(g_nodes.begin());

    if (strcmp(argv[1], "model") == 0) export_model(scene, argv[3]);
    else export_anim(scene, argv[3]);
    return 0;
}
