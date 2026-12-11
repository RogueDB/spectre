#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "driver/boot_modes.h"
#include "driver/terminal_modes.h"

namespace rogue
{
    namespace
    {
        namespace fs = std::filesystem;

        class TerminalModesTest : public ::testing::Test
        {
        protected:
            EditorState m_state{};
            OutboxSet m_outboxes{};
            fs::path m_tempRoot{};

            fs::path m_subDir{};
            fs::path m_regularFile{};

            void SetUp() override
            {
                std::error_code ec{};
                m_tempRoot = fs::weakly_canonical(fs::temp_directory_path(ec) / "rogue_term_modes_test", ec);
                m_subDir = m_tempRoot / "child";
                m_regularFile = m_tempRoot / "not_a_dir.txt";

                fs::create_directories(m_subDir, ec);
                {
                    std::ofstream f{ m_regularFile };
                    f << "hello";
                }

                Workspace ws{};
                ws.m_id = 1U;
                ws.m_activeDirectory = m_tempRoot.string();

                Buffer buf{};
                buf.m_id = 1U;
                buf.setTerminalName("1");
                buf.m_isColdEvicted = false;

                Window win{};
                win.m_id = 1U;
                win.m_bufferId = buf.m_id;

                ws.m_buffers.push_back(std::move(buf));
                ws.m_windows.push_back(std::move(win));
                ws.m_activeWindowId = 1U;

                m_state.m_workspaces.m_workspaces.push_back(std::move(ws));
                m_state.m_workspaces.m_activeIndex = 0ULL;

                LiveTerminalSession& session{ m_state.m_terminals.emplace_back() };
                session.m_workspaceId = 1U;
                session.m_bufferId = 1U;
                session.m_workingDir = m_tempRoot.string();

                session.m_screen = TerminalScreen{ 24U, 80U, kDefaultMaxTerminalLines };
                session.m_screen.setPrompt(formatTerminalPrompt(session.m_workingDir));
            }

            void TearDown() override
            {
                std::error_code ec{};
                fs::remove_all(m_tempRoot, ec);
            }

            LiveTerminalSession& session()
            { return m_state.m_terminals.front(); }
        };

        // ---------------------------------------------------------------------
        // 1. updateTerminalPromptForCdCommand: Parsing, Paths & Guards
        // ---------------------------------------------------------------------

        TEST_F(TerminalModesTest, CdCommandUpdatesWorkingDirForValidTargetsOnly)
        {
            const std::string initialDir{ session().m_workingDir };

            // Non-cd commands and prefix collisions are ignored
            updateTerminalPromptForCdCommand(session(), "ls -la");
            updateTerminalPromptForCdCommand(session(), "cdrom child");
            updateTerminalPromptForCdCommand(session(), " ");
            EXPECT_EQ(session().m_workingDir, initialDir);

            // Relative cd with leading/trailing whitespace
            updateTerminalPromptForCdCommand(session(), " \t cd child \t ");
            EXPECT_EQ(session().m_workingDir, m_subDir.string());

            // Parent directory (..)
            updateTerminalPromptForCdCommand(session(), "cd ..");
            EXPECT_EQ(session().m_workingDir, m_tempRoot.string());

            // Absolute path
            updateTerminalPromptForCdCommand(session(), "cd " + m_subDir.string());
            EXPECT_EQ(session().m_workingDir, m_subDir.string());

            // Non-existent path and regular file do not change workingDir
            updateTerminalPromptForCdCommand(session(), "cd does_not_exist_xyz");
            EXPECT_EQ(session().m_workingDir, m_subDir.string());

            updateTerminalPromptForCdCommand(session(), "cd " + m_regularFile.string());
            EXPECT_EQ(session().m_workingDir, m_subDir.string());
        }

        // ---------------------------------------------------------------------
        // 2. Session & Null-Codepoint Guards
        // ---------------------------------------------------------------------

        TEST_F(TerminalModesTest, GuardsReturnNoopWithoutSessionOrWithNullChar)
        {
            const CommandArgs empty{};

            // Null codepoint guard
            CommandArgs nullCh{};
            nullCh.m_char = 0U;
            EXPECT_EQ(stepTermAppendChar(m_state, m_outboxes, nullCh).m_damage, DamageNone);

            // Exit to normal always swaps to &kNormalMode
            EXPECT_EQ(stepTermExitToNormal(m_state, m_outboxes, empty).m_hotSwapMode, &kNormalMode);

            // No matching terminal session -> all steps return DamageNone
            m_state.m_terminals.clear();
            CommandArgs chA{};
            chA.m_char = U'a';
            EXPECT_EQ(stepTermAppendChar(m_state, m_outboxes, chA).m_damage, DamageNone);

            EXPECT_EQ(stepTermCommitLine(m_state, m_outboxes, empty).m_damage, DamageNone);
            EXPECT_EQ(stepTermBackspace(m_state, m_outboxes, empty).m_damage, DamageNone);
            EXPECT_EQ(stepTermInterrupt(m_state, m_outboxes, empty).m_damage, DamageNone);
        }

        // ---------------------------------------------------------------------
        // 3. Pending Input, Commit, History Boundaries & Interrupt
        // ---------------------------------------------------------------------

        TEST_F(TerminalModesTest, InputCommitHistoryAndInterrupt)
        {
            const CommandArgs empty{};

            // Empty history returns DamageNone
            EXPECT_EQ(stepTermHistoryUp(m_state, m_outboxes, empty).m_damage, DamageNone);
            EXPECT_EQ(stepTermHistoryDown(m_state, m_outboxes, empty).m_damage, DamageNone);

            // Type "cd child" and commit -> updates workingDir & records history
            for (const char c : std::string_view{ "cd child" })
            {
                CommandArgs a{};
                a.m_char = static_cast<char32_t>(c);
                EXPECT_NE(stepTermAppendChar(m_state, m_outboxes, a).m_damage, DamageNone);
            }
            EXPECT_EQ(session().m_screen.pendingInput(), "cd child");

            EXPECT_NE(stepTermCommitLine(m_state, m_outboxes, empty).m_damage, DamageNone);
            EXPECT_TRUE(session().m_screen.pendingInput().empty());
            EXPECT_EQ(session().m_workingDir, m_subDir.string());

            // History up recalls "cd child"
            EXPECT_NE(stepTermHistoryUp(m_state, m_outboxes, empty).m_damage, DamageNone);
            EXPECT_EQ(session().m_screen.pendingInput(), "cd child");

            // Interrupt clears pending input and feeds ^C
            EXPECT_NE(stepTermInterrupt(m_state, m_outboxes, empty).m_damage, DamageNone);
            EXPECT_TRUE(session().m_screen.pendingInput().empty());
        }
    } // namespace
} // namespace rogue