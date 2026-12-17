/* FBX -> JSON exporter for the ZEngine Unity-style importer.
 *
 * Uses ufbx (single-file FBX SDK-level parser). Two modes:
 *   fbx_export model <file.fbx>  -> skeleton, mesh vertices/indices, skin, bindposes
 *   fbx_export anim  <file.fbx>  -> 30 fps resampled local TRS tracks (Unity
 *                                  ModelImporter resampleCurves / sampleRate 30)
 *
 * Unity semantics used downstream:
 *   - bindposes[i] = geometry_to_bone (mesh local -> bone local), i.e. inverse
 *     of the bone's bind-pose localToWorld, exactly Mesh.bindposes[]
 *   - animation curves are absolute local TRS of each bone's Transform
 *   - SkinnedMeshRenderer: outPose[i] = pose[skeletonIndices[i]] * bindposes[i]
 */
#include "ufbx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void jstr(ufbx_string s)
{
    putchar('"');
    for (size_t i = 0; i < s.length; i++) {
        char c = s.data[i];
        if (c == '"' || c == '\\') putchar('\\');
        putchar(c);
    }
    putchar('"');
}

static void vec3(ufbx_vec3 v) { printf("[%.7f,%.7f,%.7f]", v.x, v.y, v.z); }
static void quat(ufbx_quat q) { printf("[%.7f,%.7f,%.7f,%.7f]", q.x, q.y, q.z, q.w); }

/* ufbx_matrix is column-major; emit row-major 16 floats for ZEngine Matrix4x4. */
static void mat4(ufbx_matrix m)
{
    printf("[");
    for (int r = 0; r < 4; r++) {
        if (r) printf(",");
        for (int c = 0; c < 4; c++) {
            if (c) printf(",");
            double v = (r == 3) ? (c == 3 ? 1.0 : 0.0) : m.v[c * 3 + r];
            printf("%.7f", v);
        }
    }
    printf("]");
}

static int node_index(ufbx_scene *s, ufbx_node *n)
{
    if (!n) return -1;
    for (size_t i = 0; i < s->nodes.count; i++)
        if (s->nodes.data[i] == n) return (int)i;
    return -1;
}

static int export_model(ufbx_scene *s)
{
    printf("{\"skeleton\":[");
    for (size_t i = 0; i < s->nodes.count; i++) {
        ufbx_node *n = s->nodes.data[i];
        if (i) printf(",");
        printf("{\"name\":"); jstr(n->name);
        printf(",\"parent\":%d,\"t\":", node_index(s, n->parent)); vec3(n->local_transform.translation);
        printf(",\"r\":"); quat(n->local_transform.rotation);
        printf(",\"s\":"); vec3(n->local_transform.scale);
        printf(",\"world\":"); mat4(n->node_to_world);
        printf("}");
    }
    printf("],");

    /* Pick the mesh with the most vertices (LOD3 has a few tiny extra meshes). */
    ufbx_mesh *mesh = NULL;
    for (size_t i = 0; i < s->meshes.count; i++)
        if (!mesh || s->meshes.data[i]->num_vertices > mesh->num_vertices) mesh = s->meshes.data[i];
    if (!mesh) { printf("\"vertices\":[]}\n"); return 0; }

    /* Expand to index (face-corner) vertices, exactly like Unity's mesh
       import: ufbx's normal/UV/skin attributes are indexed up to num_indices,
       not num_vertices, so a per-logical-vertex export would scramble UVs. */
    printf("\"vertices\":[");
    for (size_t i = 0; i < mesh->num_indices; i++) {
        uint32_t vi = mesh->vertex_indices.data[i];
        ufbx_vec3 p = mesh->vertices.data[vi];
        ufbx_vec3 nn = mesh->vertex_normal.exists
            ? mesh->vertex_normal.values.data[mesh->vertex_normal.unique_per_vertex ? vi : mesh->vertex_normal.indices.data[i]]
            : (ufbx_vec3){0,0,1};
        ufbx_vec2 uv = mesh->vertex_uv.exists
            ? mesh->vertex_uv.values.data[mesh->vertex_uv.unique_per_vertex ? vi : mesh->vertex_uv.indices.data[i]]
            : (ufbx_vec2){0,0};
        if (i) printf(",");
        printf("[%.7f,%.7f,%.7f,%.7f,%.7f,%.7f,0,0,0,%.7f,%.7f]",
               p.x,p.y,p.z,nn.x,nn.y,nn.z,uv.x,uv.y);
    }
    printf("],");

    printf("\"indices\":[");
    size_t k = 0;
    for (size_t f = 0; f < mesh->num_faces; f++) {
        ufbx_face face = mesh->faces.data[f];
        /* Triangulate a convex polygon fan; FBX faces from Mixamo/Unity are tris. */
        for (size_t j = 1; j + 1 < face.num_indices; j++) {
            if (k) printf(",");
            printf("%u,%u,%u",
                   face.index_begin,
                   face.index_begin + j,
                   face.index_begin + j + 1);
            k++;
        }
    }
    printf("],");

    printf("\"clusters\":[");
    ufbx_skin_deformer *def = mesh->skin_deformers.count ? mesh->skin_deformers.data[0] : NULL;
    if (def) {
        for (size_t i = 0; i < def->clusters.count; i++) {
            ufbx_skin_cluster *c = def->clusters.data[i];
            if (i) printf(",");
            printf("{\"bone\":%d,\"bindpose\":", node_index(s, c->bone_node));
            mat4(c->geometry_to_bone);
            printf(",\"name\":"); jstr(c->bone_node ? c->bone_node->name : c->name);
            printf("}");
        }
    }
    printf("],");

    printf("\"weights\":[");
    if (def) {
        for (size_t v = 0; v < mesh->num_indices; v++) {
            if (v) printf(",");
            printf("[");
            uint32_t vi = mesh->vertex_indices.data[v];
            ufbx_skin_vertex sv = vi < def->vertices.count ? def->vertices.data[vi] : (ufbx_skin_vertex){0,0};
            uint32_t cnt = sv.num_weights > 4 ? 4 : sv.num_weights;
            double sum = 0;
            for (uint32_t w = 0; w < sv.num_weights; w++) sum += def->weights.data[sv.weight_begin + w].weight;
            if (sum <= 0) sum = 1;
            for (uint32_t w = 0; w < 4; w++) {
                if (w) printf(",");
                if (w < cnt) {
                    ufbx_skin_weight sw = def->weights.data[sv.weight_begin + w];
                    printf("[%u,%.7f]", sw.cluster_index, sw.weight / sum);
                } else printf("[0,0.0]");
            }
            printf("]");
        }
    }
    printf("]}\n");
    return 0;
}

static int export_anim(ufbx_scene *s)
{
    if (!s->anim_stacks.count || !s->anim_stacks.data[0]->anim) {
        printf("{\"frames\":0,\"tracks\":[]}\n"); return 0;
    }
    ufbx_bake_opts opts; memset(&opts, 0, sizeof(opts));
    opts.resample_rate = 30.0;      /* Unity m_SampleRate: 30 */
    opts.trim_start_time = true;    /* Unity resampleCurves starts at t=0 */
    ufbx_error err;
    ufbx_baked_anim *b = ufbx_bake_anim(s, s->anim_stacks.data[0]->anim, &opts, &err);
    if (!b) { fprintf(stderr, "bake failed: %s\n", err.description.data); return 1; }
    size_t frames = (size_t)(b->playback_duration * 30.0 + 0.5);
    if (frames < 1) frames = 1;

    printf("{\"name\":"); jstr(s->anim_stacks.data[0]->name);
    printf(",\"fps\":30,\"duration\":%.7f,\"frames\":%zu,\"nodes\":[", b->playback_duration, frames);
    for (size_t i = 0; i < s->nodes.count; i++) {
        if (i) printf(",");
        jstr(s->nodes.data[i]->name);
    }
    printf("],\"parents\":[");
    for (size_t i = 0; i < s->nodes.count; i++) {
        if (i) printf(",");
        printf("%d", node_index(s, s->nodes.data[i]->parent));
    }
    printf("],\"rests\":[");
    for (size_t i = 0; i < s->nodes.count; i++) {
        ufbx_node *n = s->nodes.data[i];
        if (i) printf(",");
        printf("{\"t\":"); vec3(n->local_transform.translation);
        printf(",\"r\":"); quat(n->local_transform.rotation);
        printf(",\"s\":"); vec3(n->local_transform.scale);
        printf("}");
    }
    printf("],\"tracks\":[");
    int first = 1;
    for (size_t t = 0; t < b->nodes.count; t++) {
        ufbx_baked_node *bn = &b->nodes.data[t];
        size_t id = bn->typed_id;
        if (id >= s->nodes.count) continue;
        if (!first) printf(","); first = 0;
        printf("{\"node\":%zu,\"r\":[", id);
        for (size_t f = 0; f < frames; f++) {
            if (f) printf(",");
            ufbx_quat q = bn->constant_rotation ? bn->rotation_keys.data[0].value
                : bn->rotation_keys.data[f < bn->rotation_keys.count ? f : bn->rotation_keys.count - 1].value;
            quat(q);
        }
        printf("],\"t\":[");
        for (size_t f = 0; f < frames; f++) {
            if (f) printf(",");
            ufbx_vec3 v = bn->constant_translation ? bn->translation_keys.data[0].value
                : bn->translation_keys.data[f < bn->translation_keys.count ? f : bn->translation_keys.count - 1].value;
            vec3(v);
        }
        printf("],\"s\":[");
        for (size_t f = 0; f < frames; f++) {
            if (f) printf(",");
            ufbx_vec3 v = bn->constant_scale ? bn->scale_keys.data[0].value
                : bn->scale_keys.data[f < bn->scale_keys.count ? f : bn->scale_keys.count - 1].value;
            vec3(v);
        }
        printf("]}");
    }
    printf("]}\n");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: fbx_export model|anim <file.fbx>\n"); return 2; }
    // Do NOT bake axes/units here: ufbx bakes animation curves but leaves
    // geometry_to_bone / local_transform unscaled, and Unity's ModelImporter
    // applies ONE consistent conversion to everything. Keep all outputs in the
    // FBX's original frame (cm) and let the importer scale uniformly by 0.01.
    ufbx_error err;
    ufbx_scene *s = ufbx_load_file(argv[2], NULL, &err);
    if (!s) { fprintf(stderr, "load: %s\n", err.description.data); return 1; }
    int r = strcmp(argv[1], "model") == 0 ? export_model(s) : export_anim(s);
    ufbx_free_scene(s);
    return r;
}
