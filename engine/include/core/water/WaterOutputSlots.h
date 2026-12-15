#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Phyxel::Core::Water {

/// Tracks versioned water outputs shared by an asynchronous producer and the graphics queue.
/// A slot may be written only after the graphics serial that last read it has completed. The
/// currently drawn and fence-pending producer slots are never candidates for reuse.
class WaterOutputSlots {
public:
    explicit WaterOutputSlots(std::size_t count) : m_slots(count) {}

    int beginProduce(uint64_t completedGraphicsSerial) {
        if (m_producing >= 0) return -1;
        int best = -1;
        for (std::size_t i = 0; i < m_slots.size(); ++i) {
            const Slot& slot = m_slots[i];
            if (static_cast<int>(i) == m_current || slot.producing || slot.ready ||
                slot.lastGraphicsSerial > completedGraphicsSerial) continue;
            if (best < 0 || slot.version < m_slots[static_cast<std::size_t>(best)].version)
                best = static_cast<int>(i);
        }
        if (best >= 0) {
            m_slots[static_cast<std::size_t>(best)].producing = true;
            m_producing = best;
        }
        return best;
    }

    void finishProduce(int slot, uint64_t version) {
        if (slot < 0 || slot != m_producing || static_cast<std::size_t>(slot) >= m_slots.size()) return;
        Slot& out = m_slots[static_cast<std::size_t>(slot)];
        out.producing = false;
        out.ready = true;
        out.version = version;
        m_producing = -1;
    }

    bool promoteReady() {
        int newest = -1;
        for (std::size_t i = 0; i < m_slots.size(); ++i) {
            const Slot& slot = m_slots[i];
            if (!slot.ready) continue;
            if (newest < 0 || slot.version > m_slots[static_cast<std::size_t>(newest)].version)
                newest = static_cast<int>(i);
        }
        if (newest < 0) return false;
        m_slots[static_cast<std::size_t>(newest)].ready = false;
        m_current = newest;
        return true;
    }

    void markCurrentGraphicsUse(uint64_t graphicsSerial) {
        if (m_current < 0) return;
        Slot& slot = m_slots[static_cast<std::size_t>(m_current)];
        slot.lastGraphicsSerial = std::max(slot.lastGraphicsSerial, graphicsSerial);
    }

    int current() const { return m_current; }
    int producing() const { return m_producing; }

private:
    struct Slot {
        uint64_t version = 0;
        uint64_t lastGraphicsSerial = 0;
        bool producing = false;
        bool ready = false;
    };

    std::vector<Slot> m_slots;
    int m_current = -1;
    int m_producing = -1;
};

/// Cross-queue ownership for pressure output. Three pressure slots decouple the
/// output from the two graphics frames in flight: graphics consumes the preceding
/// water output while water writes a spare slot. A slot is reused only after the
/// last graphics serial that consumed it has completed.
class WaterFrameSync {
public:
    static constexpr std::size_t kFrameSlots = 3;

    void beginFrame(uint64_t completedGraphicsSerial, uint64_t nextGraphicsSerial) {
        m_read = m_writeRecorded ? m_write : -1;
        if (m_read >= 0) {
            Slot& read = m_slots[static_cast<std::size_t>(m_read)];
            read.lastGraphicsSerial = std::max(read.lastGraphicsSerial, nextGraphicsSerial);
            m_readReady = read.waterReady;
            m_readTag = read.tag;
        } else {
            m_readReady = 0;
            m_readTag = 0;
        }

        int best = -1;
        for (std::size_t i = 0; i < m_slots.size(); ++i) {
            if (static_cast<int>(i) == m_read) continue;
            const Slot& candidate = m_slots[i];
            if (best < 0) {
                best = static_cast<int>(i);
                continue;
            }
            const Slot& selected = m_slots[static_cast<std::size_t>(best)];
            const bool candidateFree = candidate.lastGraphicsSerial <= completedGraphicsSerial;
            const bool selectedFree = selected.lastGraphicsSerial <= completedGraphicsSerial;
            if ((candidateFree && !selectedFree) ||
                (candidateFree == selectedFree && candidate.lastGraphicsSerial < selected.lastGraphicsSerial))
                best = static_cast<int>(i);
        }
        m_write = best;
        const uint64_t owner = m_write >= 0 ? m_slots[static_cast<std::size_t>(m_write)].lastGraphicsSerial : 0;
        m_graphicsBeforeWrite = owner > completedGraphicsSerial ? owner : 0;
        m_writeRecorded = false;
    }

    uint64_t graphicsValueBeforePressureWrite() const {
        return m_graphicsBeforeWrite;
    }

    void recordPressureWrite(uint64_t waterValue, uint32_t tag) {
        if (m_write < 0) return;
        Slot& written = m_slots[static_cast<std::size_t>(m_write)];
        written.waterReady = std::max(written.waterReady, waterValue);
        written.tag = tag;
        m_writeRecorded = true;
    }

    uint64_t graphicsValueBeforeWaterRead(uint64_t surfaceReadyValue) const {
        return std::max(surfaceReadyValue, m_readReady);
    }

    uint32_t pressureWriteSlot() const { return m_write >= 0 ? static_cast<uint32_t>(m_write) : 0u; }
    uint32_t pressureReadSlot() const { return m_read >= 0 ? static_cast<uint32_t>(m_read) : 0u; }
    uint32_t pressureReadTag() const { return m_readTag; }

private:
    struct Slot {
        uint64_t lastGraphicsSerial = 0;
        uint64_t waterReady = 0;
        uint32_t tag = 0;
    };
    std::array<Slot, kFrameSlots> m_slots{};
    uint64_t m_graphicsBeforeWrite = 0;
    uint64_t m_readReady = 0;
    uint32_t m_readTag = 0;
    int m_read = -1;
    int m_write = -1;
    bool m_writeRecorded = false;
};

}  // namespace Phyxel::Core::Water
