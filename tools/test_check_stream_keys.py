"""Tests of tools/check_stream_keys.py (python3 -I tools/test_check_stream_keys.py): a key an encoder
writes and its decoder never reads fails (#1018), a key a decoder reads through a lambda with more
than one argument counts as read, and a key old files carry stays in the table. No build tree."""

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_stream_keys  # noqa: E402

SCHEMA = """\
        {NestedKind::Texture, {"path", "paths", "hasEmptyFaces"}},
"""

COMPONENT = """\
constexpr const char* kPlayerKeys[] = {"enabled", "speed"};
const ComponentDesc kPlayerDesc{
    .type = ComponentType::PlayerComponent,
    .codec = &codec,
    .extraKeys = kPlayerKeys,
};
"""


def stream(texture_writes, player_reads):
    return """\
YAML::Node editor::Stream::encodeTexture(const Texture& texture, bool embedData) {
    YAML::Node node;
    node["paths"] = paths;
%s    return node;
}

Texture editor::Stream::decodeTexture(const YAML::Node& node) {
    if (node["paths"]) texture.setCubePath(0, node["paths"][0].as<std::string>());
    return texture;
}

YAML::Node editor::Stream::encodePlayerComponent(const PlayerComponent& player) {
    YAML::Node node;
    node["enabled"] = player.enabled;
    node["speed"] = player.speed;
    return node;
}

PlayerComponent editor::Stream::decodePlayerComponent(const YAML::Node& node) {
    PlayerComponent player;
    auto boolean = [&node](const char* key, bool fallback) {
        return node[key] ? node[key].as<bool>() : fallback;
    };
%s    return player;
}
""" % (texture_writes, player_reads)


class StreamKeys(unittest.TestCase):
    def run_check(self, texture_writes, player_reads):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "editor" / "reflect" / "components").mkdir(parents=True)
            (root / "editor" / "Stream.cpp").write_text(stream(texture_writes, player_reads))
            (root / "editor" / "StreamSchema.cpp").write_text(SCHEMA)
            (root / "editor" / "reflect" / "components" / "Player.cpp").write_text(COMPONENT)
            err = io.StringIO()
            with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
                code = check_stream_keys.main(str(root), [])
            return code, err.getvalue()

    def test_a_key_written_and_never_read_fails(self):
        code, err = self.run_check('    node["hasEmptyFaces"] = empty;\n', '    player.enabled = boolean("enabled", true);\n'
                                   '    player.speed = node["speed"].as<float>();\n')
        self.assertEqual(code, 1, err)
        self.assertIn("Texture: written by encodeTexture but never read by decodeTexture: hasEmptyFaces", err)

    def test_a_key_old_files_carry_stays_in_the_table_unwritten(self):
        code, err = self.run_check("", '    player.enabled = boolean("enabled", true);\n    player.speed = node["speed"].as<float>();\n')
        self.assertEqual(code, 0, err)

    def test_a_two_argument_lambda_reads_its_key(self):
        # without the boolean("enabled", ...) read, "enabled" is written and never read
        code, err = self.run_check("", '    player.speed = node["speed"].as<float>();\n')
        self.assertEqual(code, 1, err)
        self.assertIn("PlayerComponent: written by encodePlayerComponent but never read by decodePlayerComponent: enabled", err)


if __name__ == "__main__":
    unittest.main()
