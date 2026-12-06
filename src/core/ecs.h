#pragma once

#include <cstdint>
#include <cstddef>
#include <vector>

// Stable identity is separate from a dense-pool index. Entities are append-only
// in the current simulation, so IDs are never recycled and need no generation
// counter. Survivor/Zombie/Site vectors remain the cache-friendly component
// pools; this registry lets systems and the future viewer refer to them safely.
struct EntityId {
    std::uint64_t value = 0; // zero is invalid
    explicit operator bool() const { return value != 0; }
};

inline bool operator==(EntityId a, EntityId b) { return a.value == b.value; }
inline bool operator!=(EntityId a, EntityId b) { return !(a == b); }
inline bool operator<(EntityId a, EntityId b) { return a.value < b.value; }

enum class EntityKind : std::uint8_t { Survivor, Zombie, Site };
inline constexpr const char* ENTITY_KIND_NAME[] = {"survivor", "zombie", "site"};

struct EntityRecord {
    EntityId id{};
    EntityKind kind = EntityKind::Survivor;
    std::uint32_t componentIndex = 0;
};

class EntityRegistry {
public:
    EntityId create(EntityKind kind, std::uint32_t componentIndex) {
        const EntityId id{static_cast<std::uint64_t>(records.size()) + 1};
        records.push_back({id, kind, componentIndex});
        return id;
    }

    const EntityRecord* resolve(EntityId id) const {
        if (!id || id.value > records.size()) return nullptr;
        const EntityRecord& record = records[static_cast<std::size_t>(id.value - 1)];
        return record.id == id ? &record : nullptr;
    }

    std::size_t size() const { return records.size(); }
    const std::vector<EntityRecord>& all() const { return records; }

private:
    std::vector<EntityRecord> records;
};
