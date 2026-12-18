"""改造 ART_OS_AC90_HD.unity：把 BoardMesh 从单 mesh 拆成 10 个子 mesh 引用。

BoardMesh 本体保留 part00（fileID 4300000，已是现状），在其下新增 part01~part09
共 9 个子 GameObject，每个挂 Transform + MeshFilter + MeshRenderer，引用
4300001~4300009。这是「超 65k 顶点拆分」方案的场景侧落地。
"""

import sys

PATH = 'G:/OSGame/Client_proj/Project/Assets/Scenes/pvp/ART_OS_AC90_HD.unity'
GUID = '179e8c209f43c50e5f0b084cd48e6ae4'
MAT_GUID = 'c4208170809bc064d95f126768f9b9d9'
NUM_PARTS = 9  # part01..part09（part00 由 BoardMesh 本体引用）


def gameobject(go_id, transform_id, mf_id, mr_id, name):
    return (
        "--- !u!1 &%d\n"
        "GameObject:\n"
        "  m_ObjectHideFlags: 0\n"
        "  m_CorrespondingSourceObject: {fileID: 0}\n"
        "  m_PrefabInstance: {fileID: 0}\n"
        "  m_PrefabAsset: {fileID: 0}\n"
        "  serializedVersion: 6\n"
        "  m_Component:\n"
        "  - component: {fileID: %d}\n"
        "  - component: {fileID: %d}\n"
        "  - component: {fileID: %d}\n"
        "  m_Layer: 0\n"
        "  m_Name: %s\n"
        "  m_TagString: Untagged\n"
        "  m_Icon: {fileID: 0}\n"
        "  m_NavMeshLayer: 0\n"
        "  m_StaticEditorFlags: 0\n"
        "  m_IsActive: 1\n" % (go_id, transform_id, mf_id, mr_id, name))


def transform(t_id, go_id, father_id):
    return (
        "--- !u!4 &%d\n"
        "Transform:\n"
        "  m_ObjectHideFlags: 0\n"
        "  m_CorrespondingSourceObject: {fileID: 0}\n"
        "  m_PrefabInstance: {fileID: 0}\n"
        "  m_PrefabAsset: {fileID: 0}\n"
        "  m_GameObject: {fileID: %d}\n"
        "  serializedVersion: 2\n"
        "  m_LocalRotation: {x: 0, y: 0, z: 0, w: 1}\n"
        "  m_LocalPosition: {x: 0, y: 0, z: 0}\n"
        "  m_LocalScale: {x: 1, y: 1, z: 1}\n"
        "  m_ConstrainProportionsScale: 0\n"
        "  m_Children: []\n"
        "  m_Father: {fileID: %d}\n"
        "  m_LocalEulerAnglesHint: {x: 0, y: 0, z: 0}\n" % (t_id, go_id, father_id))


def meshfilter(mf_id, go_id, fileid):
    return (
        "--- !u!33 &%d\n"
        "MeshFilter:\n"
        "  m_ObjectHideFlags: 0\n"
        "  m_CorrespondingSourceObject: {fileID: 0}\n"
        "  m_PrefabInstance: {fileID: 0}\n"
        "  m_PrefabAsset: {fileID: 0}\n"
        "  m_GameObject: {fileID: %d}\n"
        "  m_Mesh: {fileID: %d, guid: %s, type: 3}\n" % (mf_id, go_id, fileid, GUID))


def meshrenderer(mr_id, go_id):
    return (
        "--- !u!23 &%d\n"
        "MeshRenderer:\n"
        "  m_ObjectHideFlags: 0\n"
        "  m_CorrespondingSourceObject: {fileID: 0}\n"
        "  m_PrefabInstance: {fileID: 0}\n"
        "  m_PrefabAsset: {fileID: 0}\n"
        "  m_GameObject: {fileID: %d}\n"
        "  m_Enabled: 1\n"
        "  m_CastShadows: 1\n"
        "  m_ReceiveShadows: 1\n"
        "  m_DynamicOccludee: 1\n"
        "  m_StaticShadowCaster: 0\n"
        "  m_MotionVectors: 1\n"
        "  m_LightProbeUsage: 1\n"
        "  m_ReflectionProbeUsage: 1\n"
        "  m_RayTracingMode: 2\n"
        "  m_RenderingLayerMask: 1\n"
        "  m_RendererPriority: 0\n"
        "  m_Materials:\n"
        "  - {fileID: 2100000, guid: %s, type: 2}\n"
        "  m_StaticBatchInfo:\n"
        "    firstSubMesh: 0\n"
        "    subMeshCount: 0\n"
        "  m_StaticBatchRoot: {fileID: 0}\n"
        "  m_ProbeAnchor: {fileID: 0}\n"
        "  m_LightProbeVolumeOverride: {fileID: 0}\n"
        "  m_ScaleInLightmap: 1\n"
        "  m_ReceiveGI: 1\n"
        "  m_PreserveUVs: 0\n"
        "  m_IgnoreNormalsForChartDetection: 0\n"
        "  m_ImportantGI: 0\n"
        "  m_StitchLightmapSeams: 1\n"
        "  m_SelectedEditorRenderState: 3\n"
        "  m_MinimumChartSize: 4\n"
        "  m_AutoUVMaxDistance: 0.5\n"
        "  m_AutoUVMaxAngle: 89\n"
        "  m_LightmapParameters: {fileID: 0}\n"
        "  m_SortingLayerID: 0\n"
        "  m_SortingLayer: 0\n"
        "  m_SortingOrder: 0\n"
        "  m_AdditionalVertexStreams: {fileID: 0}\n" % (mr_id, go_id, MAT_GUID))


def main():
    with open(PATH, 'r', encoding='utf-8') as f:
        text = f.read()

    # 生成 part01~part09 文档
    docs = []
    child_entries = []
    for i in range(1, NUM_PARTS + 1):
        go_id = 100101 + i
        t_id = 100111 + i
        mf_id = 100121 + i
        mr_id = 100131 + i
        fileid = 4300000 + i
        name = "BoardMesh_part%02d" % i
        docs.append(gameobject(go_id, t_id, mf_id, mr_id, name))
        docs.append(transform(t_id, go_id, 100008))
        docs.append(meshfilter(mf_id, go_id, fileid))
        docs.append(meshrenderer(mr_id, go_id))
        child_entries.append("  - {fileID: %d}" % t_id)

    new_block = "\n".join(docs) + "\n"
    child_block = "\n".join(child_entries)

    # 1. Transform 100008 的 m_Children: [] -> 9 个子节点
    old = "  m_Children: []\n  m_Father: {fileID: 100006}"
    new = "  m_Children:\n" + child_block + "\n  m_Father: {fileID: 100006}"
    # 只在 Transform 100008 块内替换（用 m_GameObject: {fileID: 100007} 上下文锚定）
    anchor = "  m_GameObject: {fileID: 100007}\n  serializedVersion: 2\n  m_LocalRotation: {x: 0, y: 0, z: 0, w: 1}\n  m_LocalPosition: {x: 0, y: 0, z: 0}\n  m_LocalScale: {x: 1, y: 1, z: 1}\n  m_ConstrainProportionsScale: 0\n  m_Children: []\n  m_Father: {fileID: 100006}"
    if anchor not in text:
        raise SystemExit("ERROR: Transform 100008 anchor not found")
    new_anchor = anchor.replace("  m_Children: []\n  m_Father: {fileID: 100006}",
                                "  m_Children:\n" + child_block + "\n  m_Father: {fileID: 100006}")
    text = text.replace(anchor, new_anchor, 1)

    # 2. 在 SceneRoots 之前插入新文档
    marker = "--- !u!1660057539 &9223372036854775807"
    idx = text.rfind(marker)
    if idx < 0:
        raise SystemExit("ERROR: SceneRoots marker not found")
    text = text[:idx] + new_block + text[idx:]

    with open(PATH, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)

    print("scene updated: BoardMesh keeps part00 + %d sub-meshes (part01..part09)" % NUM_PARTS)


if __name__ == '__main__':
    main()
