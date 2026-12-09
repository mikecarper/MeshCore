"""Exercise production repeater receive/dispatch against mutating CLI handlers."""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile
import unittest

from test_replay_reset_integration import extract_braced
from test_morse_tx import compile_run, portable_radio_header

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "examples/simple_repeater/MyMesh.cpp"
FIXTURE = ROOT / "test/fixtures/remote_cli_command_identity/test.cpp"


class RemoteCliCommandIdentityTest(unittest.TestCase):
    def test_companion_commands_use_observer_compatible_wire_text(self):
        companion = (ROOT / "examples/companion_radio/MyMesh.cpp").read_text(encoding="utf-8")
        start = companion.index("const bool is_cli = ", companion.index("CMD_SEND_TXT_MSG && len >= 14"))
        end = companion.index('if (is_cli && strncmp(text, "backup prv.key "', start)
        routing = companion[start:end] + "}\n(void)replacement_entry;\n(void)expected_ack;\nreturn result;\n"
        chat_mesh = (ROOT / "src/helpers/BaseChatMesh.cpp").read_text(encoding="utf-8")
        wire = extract_braced(chat_mesh, "int BaseChatMesh::sendCommandData(")
        budget = re.search(r"static constexpr uint32_t ZERO_HOP_CLI_BUDGET_MS = \d+;", chat_mesh)
        self.assertIsNotNone(budget)
        retry_helpers = budget.group(0) + "\n" + extract_braced(chat_mesh, "static bool hasCliReplyPrefix(")
        wire = "#if MESH_ENABLE_ZERO_HOP_CLI_RETRY\n" + retry_helpers + "\n#endif\n" + wire
        fixture = (FIXTURE.parent / "companion.cpp").read_text(encoding="ascii")
        for retry_enabled in (0, 1):
            with self.subTest(retry_enabled=retry_enabled):
                compile_run(self, fixture,
                            flags=("-Wno-unused-parameter", f"-DMESH_ENABLE_ZERO_HOP_CLI_RETRY={retry_enabled}"),
                            headers={"app_routing.inc": routing, "command_wire.inc": wire})

    def test_wire_identity_survives_mutation_and_retries(self):
        source = SOURCE.read_text(encoding="utf-8")
        receive = extract_braced(source, "void MyMesh::onPeerDataRecv(")
        dispatch = extract_braced(source, "void __attribute__((noinline)) MyMesh::processDeferredCliCommand()")
        trim_start = source.index("  char* command_end = command + strlen(command);")
        trim_end = source.index("\n\n", trim_start)
        normalize_start = source.index("  while (*command == ' ') command++;", trim_end)
        normalize_end = source.index("  mesh::cli::normalizeCommandVerb(command);", normalize_start)
        normalize_end += len("  mesh::cli::normalizeCommandVerb(command);")
        mutation = source[trim_start:trim_end] + "\n" + source[normalize_start:normalize_end]
        # The full handler consumes this flag in its later telemetry reply
        # branch, outside this normalization-only boundary.
        mutation += "\n#if MESH_ENABLE_TELEMETRY_HISTORY\n(void)prefixed_reply;\n#endif\n"
        # setperm splits the argument in the same buffer; retain its real
        # delimiter mutation without pulling ACL/filesystem hardware into this test.
        setperm = source.index('char* hex = &command[8];', normalize_end)
        tokenize_end = source.index('uint8_t pubkey[PUB_KEY_SIZE];', setperm)
        tokenize = source[setperm:tokenize_end]
        tokenize = re.sub(r"size_t hex_len = [^;]+;", "", tokenize)
        # Close the successful-argument branch whose delimiter statement we extracted.
        mutation += '\nif (strncmp(command, "setperm ", 8) == 0) {\n' + tokenize + '\n}\n}\n'
        generated = mutation + "\n"
        acl = (ROOT / "src/helpers/ClientACL.cpp").read_text(encoding="utf-8")
        delete_start = acl.index("    num_clients--;   // delete from contacts[]")
        delete_end = acl.index("  } else {", delete_start)
        completion = extract_braced(source, "bool MyMesh::completeHostCliRequest(")
        reply = extract_braced(source, "bool MyMesh::sendRemoteCliReply(")
        serial_reply = extract_braced(source, "bool MyMesh::handleHostCliSerialReply(")
        clear = extract_braced(source, "void MyMesh::clearDeferredCliCommand()")
        packet = (ROOT / "src/Packet.cpp").read_text(encoding="utf-8")
        packet_methods = "namespace mesh {\n" + "\n".join(
            extract_braced(packet, signature) for signature in (
                "Packet::Packet()", "bool Packet::isValidPathLen(")) + "\n}\n"
        with tempfile.TemporaryDirectory(prefix="meshcore-cli-identity-") as directory:
            work = Path(directory)
            (work / "Dispatcher.h").write_text(portable_radio_header(), encoding="utf-8")
            identity = work / "helpers/IdentityStore.h"
            identity.parent.mkdir()
            identity.write_text((ROOT / "test/fixtures/radio_profiles/mocks/helpers/IdentityStore.h").read_text(encoding="ascii"), encoding="ascii")
            morse = (ROOT / "test/fixtures/morse_cli.cpp").read_text(encoding="ascii").split("int main() {", 1)[0]
            (work / "production_morse.inc").write_text(morse, encoding="ascii")
            (work / "normalization.inc").write_text(generated, encoding="utf-8")
            (work / "acl_delete.inc").write_text(acl[delete_start:delete_end], encoding="utf-8")
            (work / "production.inc").write_text("\n".join(
                (packet_methods, extract_braced(source, "static bool isTelemetryCliReader("),
                 extract_braced(source, "bool MyMesh::deferAdminQuery("),
                 *re.findall(r"^#define (?:ZERO_HOP_)?CLI_REPLY_DELAY_MILLIS\s+\d+$", source, re.M),
                 extract_braced(source, "static bool isFastZeroHopCliQuery("),
                 extract_braced(source, "static bool isFastCliRead("),
                 receive, reply, dispatch, completion, serial_reply, clear)), encoding="utf-8")
            binary = work / "cli-identity.exe"
            sanitizer = ["-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                         "-fno-pie", "-no-pie"] if sys.platform.startswith("linux") else []
            for host_enabled in (0, 1):
                with self.subTest(host_enabled=host_enabled):
                    result = subprocess.run([
                        os.environ.get("CXX", "g++"), "-std=c++17", "-Wall", "-Wextra",
                        "-Werror", "-Wno-unused-parameter", *sanitizer,
                        f"-DMESH_ENABLE_HOST_CLI={host_enabled}",
                        f"-I{work}", f"-I{ROOT / 'test/mocks'}", f"-I{ROOT / 'src'}", str(FIXTURE), "-o", str(binary),
                    ], capture_output=True, text=True, timeout=60)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    checked = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
                    self.assertEqual(checked.returncode, 0, checked.stdout + checked.stderr)
                    self.assertIn("CLI wire identity checks passed", checked.stdout)

    def test_host_completion_uses_original_wire_fingerprint(self):
        source = SOURCE.read_text(encoding="utf-8")
        completion = extract_braced(source, "bool MyMesh::completeHostCliRequest(")
        self.assertIn("deferred_cli_command.command_fingerprint", completion)
        self.assertNotIn("RemoteCliReplyCache::fingerprint(", completion)


if __name__ == "__main__":
    unittest.main()
