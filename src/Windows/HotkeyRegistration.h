#pragma once
#include <windows.h>
#include <array>

namespace dTranslate::Windows
{
    struct HotkeyChord
    {
        UINT modifiers{};
        UINT key{};
        bool operator==(HotkeyChord const&) const = default;
    };

    class HotkeyRegistration
    {
    public:
        bool Matches(size_t action, WPARAM id, LPARAM chord) const
        {
            return m_ids[action] && id == static_cast<WPARAM>(m_ids[action]) &&
                LOWORD(chord) == (m_chords[action].modifiers & ~MOD_NOREPEAT) &&
                HIWORD(chord) == m_chords[action].key;
        }
        int Id(size_t action) const { return m_ids[action]; }

        template<typename Register, typename Unregister>
        bool Apply(std::array<HotkeyChord, 2> const& desired, Register acquire, Unregister release,
            size_t& failedAction, DWORD& error)
        {
            error = ERROR_SUCCESS;
            if (desired[0] == desired[1])
            {
                failedAction = 1;
                error = ERROR_INVALID_PARAMETER;
                return false;
            }
            // Failed release attempts are retried before allocating more IDs.
            for (auto& id : m_orphans)
            {
                if (!id) continue;
                error = release(id);
                if (error != ERROR_SUCCESS) { failedAction = 0; return false; }
                id = 0;
            }
            auto discard = [&](int id)
            {
                auto status = release(id);
                if (status != ERROR_SUCCESS && status != ERROR_HOTKEY_NOT_REGISTERED)
                {
                    for (auto& orphan : m_orphans)
                        if (!orphan) { orphan = id; break; }
                    error = status;
                }
            };
            std::array<int, 2> next{};
            std::array<bool, 2> staged{};
            for (size_t i = 0; i < next.size(); ++i)
            {
                for (size_t j = 0; j < m_ids.size(); ++j)
                    if (m_ids[j] && desired[i] == m_chords[j]) next[i] = m_ids[j];
                if (next[i]) continue;
                int id = 2001;
                while (id == m_ids[0] || id == m_ids[1] || id == next[0] || id == next[1]) ++id;
                error = acquire(id, desired[i]);
                if (error != ERROR_SUCCESS)
                {
                    failedAction = i;
                    for (size_t j = 0; j < i; ++j)
                        if (staged[j]) discard(next[j]);
                    return false;
                }
                next[i] = id;
                staged[i] = true;
            }
            std::array<bool, 2> removed{};
            for (size_t i = 0; i < m_ids.size(); ++i)
            {
                int id = m_ids[i];
                if (!id || id == next[0] || id == next[1]) continue;
                error = release(id);
                if (error != ERROR_SUCCESS)
                {
                    failedAction = i;
                    for (size_t j = 0; j < i; ++j)
                    {
                        if (!removed[j]) continue;
                        auto status = acquire(m_ids[j], m_chords[j]);
                        if (status != ERROR_SUCCESS)
                        {
                            m_ids[j] = 0;
                            error = status;
                        }
                    }
                    for (size_t j = 0; j < next.size(); ++j)
                        if (staged[j]) discard(next[j]);
                    return false;
                }
                removed[i] = true;
            }
            m_ids = next;
            m_chords = desired;
            return true;
        }

        template<typename Unregister>
        void Clear(Unregister release)
        {
            for (auto& id : m_ids)
            {
                if (id) release(id);
                id = 0;
            }
            for (auto& id : m_orphans)
            {
                if (id) release(id);
                id = 0;
            }
        }

    private:
        std::array<int, 2> m_ids{};
        std::array<HotkeyChord, 2> m_chords{};
        std::array<int, 2> m_orphans{};
    };
}
