#pragma once

// Material proxies such as GaussianNoise and UniformNoise draw a new random number every time a
// material is bound: Valve's flickering security monitors, Time Machine's broken sky screens in
// its intro. The mod renders each eye with its own RenderView, so each eye drew its own numbers
// and a screen could be lit for one eye and dark for the other, a flicker that hurts to look at.
//
// StereoRandomReplay records, per caller, the numbers drawn while the left eye renders and gives
// the right eye the same numbers in the same order. A caller is a random stream object together
// with the return address of the draw, so a material whose surfaces are bound in the same order
// in both eyes gets identical values even when other draws differ between the eyes. A caller that
// draws more in the right eye than it did in the left (something only that eye sees) gets fresh
// numbers for the extra draws.

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

class StereoRandomReplay {
public:
    enum class Eye { None, Left, Right };

    struct Counts {
        std::uint32_t recorded = 0; // left-eye draws
        std::uint32_t replayed = 0; // right-eye draws answered with the left eye's number
        std::uint32_t fresh = 0;    // right-eye draws with nothing recorded to give back
    };

    static constexpr std::size_t kMaxCallers = 4096;
    static constexpr std::size_t kMaxPerCaller = 4096;

    static std::uint64_t Caller(const void *stream, const void *returnAddress)
    {
        return (static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(stream)) << 32) ^
               static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(returnAddress));
    }

    void BeginEye(Eye eye)
    {
        if (eye == Eye::Left) {
            if (m_Callers.size() > kMaxCallers)
                m_Callers.clear();
            for (auto &entry : m_Callers) {
                entry.second.values.clear();
                entry.second.next = 0;
            }
        } else if (eye == Eye::Right) {
            for (auto &entry : m_Callers)
                entry.second.next = 0;
        }
        m_Eye = eye;
    }

    void EndEye() { m_Eye = Eye::None; }

    Eye CurrentEye() const { return m_Eye; }

    // fresh() draws a new number from the game's own generator.
    template <typename Fresh>
    float Draw(std::uint64_t caller, Fresh &&fresh)
    {
        if (m_Eye == Eye::Left) {
            const float value = fresh();
            Sequence &sequence = m_Callers[caller];
            if (sequence.values.size() < kMaxPerCaller)
                sequence.values.push_back(value);
            ++m_Counts.recorded;
            return value;
        }
        if (m_Eye == Eye::Right) {
            const auto found = m_Callers.find(caller);
            if (found != m_Callers.end() && found->second.next < found->second.values.size()) {
                ++m_Counts.replayed;
                return found->second.values[found->second.next++];
            }
            ++m_Counts.fresh;
            return fresh();
        }
        return fresh();
    }

    Counts TakeCounts()
    {
        const Counts counts = m_Counts;
        m_Counts = {};
        return counts;
    }

private:
    struct Sequence {
        std::vector<float> values;
        std::size_t next = 0;
    };

    Eye m_Eye = Eye::None;
    std::unordered_map<std::uint64_t, Sequence> m_Callers;
    Counts m_Counts;
};
