"""The MCP server must compile: a syntax error anywhere in it (an unescaped quote in one tool description, 3e6db52d)
stops the whole server, so every session that restarts it loses every phyxel tool. Fast; run with any MCP change."""
import pathlib
import py_compile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]


class McpServerCompiles(unittest.TestCase):
    def test_every_mcp_script_compiles(self):
        files = sorted((ROOT / "scripts" / "mcp").glob("*.py"))
        self.assertTrue(files, "no MCP scripts found")
        for f in files:
            with self.subTest(file=f.name):
                py_compile.compile(str(f), doraise=True, cfile=None, optimize=-1)


if __name__ == "__main__":
    unittest.main()
