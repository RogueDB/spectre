#ifndef CONTROL_LEASE_H
#define CONTROL_LEASE_H

#include <cstdint>

namespace rogue
{
    enum class ControlOwner : uint8_t
    {
        User = 0,
        Agent
    };

    // Cooperative synchronization primitive for clean User <-> Agent hand-offs within a Workspace
    struct ControlLease
    {
        ControlOwner m_owner{ ControlOwner::User };
        bool m_userRequestedReturn{ false };

        [[nodiscard]] constexpr bool canUserEdit() const noexcept
        {
            return m_owner == ControlOwner::User;
        }

        [[nodiscard]] constexpr bool canAgentEdit() const noexcept
        {
            return m_owner == ControlOwner::Agent;
        }

        [[nodiscard]] constexpr bool isReturnRequested() const noexcept
        {
            return m_userRequestedReturn;
        }

        constexpr void yieldToAgent() noexcept
        {
            m_owner = ControlOwner::Agent;
            m_userRequestedReturn = false;
        }

        constexpr void requestUserControl() noexcept
        {
            if (m_owner == ControlOwner::Agent)
            {
                m_userRequestedReturn = true;
            }
        }

        constexpr void returnToUser() noexcept
        {
            m_owner = ControlOwner::User;
            m_userRequestedReturn = false;
        }
    };
}

#endif // CONTROL_LEASE_H
