#pragma once

#include "SerializedObjectIdentifier.h"

#include <stdint.h>
#include <unordered_map>
class Remapper
{
public:
    int32_t GetOrGenerateInstanceID(const SerializedObjectIdentifier& identifier);
    bool InstanceIDToSerializedObjectIdentifier(int32_t instanceID, SerializedObjectIdentifier& identifier);

    /// Unity: PersistentManager 的**只读**查询（不 mint 新 InstanceID）。
    /// GetOrGenerateInstanceID 会为未见过的 (sfIndex, lfid) 直接造一个 ID；
    /// 惰性加载 / 判断「这个引用是否已经 hydrate 过」需要纯查询，不能顺手
    /// 改变全局 ID 空间。返回 false 时 out_instanceID 保持不变。
    bool FindInstanceID(const SerializedObjectIdentifier& identifier, int32_t& out_instanceID) const;

    /// Unity: MakeObjectUnpersistent —— 注销双向映射。只应由显式的卸载/替换
    /// 路径调用；Object 析构走的是 ObjectManager 的表，这里不自动连锁
    /// （惰性加载语义允许磁盘对象仍存在时保留 ID 登记）。
    void UnregisterInstanceID(int32_t instanceID);

    void IncreaseHighestInstanceID(int increment);

private:
    std::unordered_map<SerializedObjectIdentifier, int32_t> m_SerializedObjectToInstanceID;
    std::unordered_map<int32_t, SerializedObjectIdentifier> m_InstanceIDToSerializedObject;
    /// Must start at 0: GetOrGenerateInstanceID() bumps it by 2 on first use,
    /// so an uninitialized value made every run mint a different (garbage)
    /// InstanceID space.  Unity's PersistentManager seeds highestID explicitly.
    int m_HighestInstanceID {0};
};