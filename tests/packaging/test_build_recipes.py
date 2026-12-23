# SPDX-License-Identifier: MPL-2.0
"""Every target and test that a build recipe names must exist in the CMake sources.

CMake reports an unknown target only when the recipe runs, and `ctest -R` ignores a name that
matches nothing. The recipes for packages do not run on pull requests into integration, so a
renamed target would break them unnoticed. This check reads sources only: no build tree.
"""
from pathlib import Path
import re
import shlex
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]
# Targets that CMake or CPack provides.
BUILTIN_TARGETS = {"all", "clean", "help", "install", "package", "package_source", "test"}
CREATES_TARGET = r"(?:qt6?_)?add_(?:executable|library|custom_target|plugin|qml_module)"
NAME = r"([A-Za-z0-9_.+-]+)"
SHELL_OPERATORS = {";", "&", "&&", "|", "||", ")", ">", ">>", "<"}


def tracked(*patterns):
    listed = subprocess.run(["git", "-C", str(ROOT), "ls-files", "-z", "--", *patterns],
                            check=True, capture_output=True, text=True).stdout
    return [ROOT / name for name in listed.split("\0") if name and (ROOT / name).is_file()]


def defined_names(cmake_text):
    """The targets and the CTest names that this CMake code defines."""
    text = re.sub(r"(?m)#.*$", "", cmake_text)
    targets = set(re.findall(rf"\b{CREATES_TARGET}\(\s*{NAME}", text))
    tests = set(re.findall(rf"\badd_test\(\s*NAME\s+{NAME}", text))
    # Helpers such as faifocode_add_gui_test(name ...), which name both after an argument.
    for helper, parameters, body in re.findall(
            r"\b(?:function|macro)\(\s*(\w+)([^)]*)\)(.*?)\bend(?:function|macro)\(", text, re.S):
        for position, parameter in enumerate(parameters.split()):
            reference = re.escape("${" + parameter + "}")
            calls = re.findall(rf"\b{helper}\(\s*" + r"[^\s()]+\s+" * position + NAME, text)
            if re.search(rf"\b{CREATES_TARGET}\(\s*{reference}", body):
                targets.update(calls)
            if re.search(rf"\badd_test\(\s*NAME\s+{reference}", body):
                tests.update(calls)
    return targets, tests


def commands(recipe_text):
    """Words of each CMake or CTest command line, with backslash continuations joined."""
    for line in re.sub(r"\\\n", " ", recipe_text).splitlines():
        if "--build" not in line and "ctest" not in line:
            continue
        lexer = shlex.shlex(line, posix=True, punctuation_chars=True)
        lexer.whitespace_split = True
        try:
            yield list(lexer)
        except ValueError:  # prose or a multi-line string
            yield line.split()


def built_targets(recipe_text):
    for words in commands(recipe_text):
        if "--build" not in words:
            continue
        for start in (i for i, word in enumerate(words) if word in ("--target", "-t")):
            for word in words[start + 1:]:
                if word.startswith("-") or word in SHELL_OPERATORS:
                    break
                if word.startswith("$"):  # computed when the recipe runs: no name to check
                    continue
                yield word.split("`")[0]
                if "`" in word:  # the end of an inline command in prose
                    break


def alternatives(expression):
    """The names an expression of literals and groups matches: a_(b|c(d|e)) gives a_b, a_cd, a_ce."""
    def parse(position):
        names, branch = set(), {""}
        while position < len(expression) and expression[position] != ")":
            if expression[position] == "|":
                names, branch = names | branch, {""}
            elif expression[position] == "(":
                group, position = parse(position + 1)
                branch = {before + name for before in branch for name in group}
            else:
                branch = {name + expression[position] for name in branch}
            position += 1
        return names | branch, position
    return parse(0)[0]


def selected_tests(recipe_text):
    """The names that an anchored `ctest -R` expression selects: ^a_(b|c)$ gives a_b and a_c."""
    for words in commands(recipe_text):
        if "ctest" not in words:
            continue
        for option, expression in zip(words, words[1:]):
            if option in ("-R", "--tests-regex") and re.fullmatch(r"\^[\w()|-]+\$", expression):
                yield from alternatives(expression[1:-1])


class BuildRecipesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        sources = "\n".join(path.read_text(encoding="utf-8")
                            for path in tracked("CMakeLists.txt", "*/CMakeLists.txt", "*.cmake"))
        cls.targets, cls.tests = defined_names(sources)
        cls.recipes = {path.relative_to(ROOT): path.read_text(encoding="utf-8")
                       for path in tracked("*.sh", ".github/*.yml", "packaging/*Dockerfile*",
                                           "docs/*.md", "*.md")}

    def test_recipes_build_targets_that_exist(self):
        checked = 0
        for path, text in self.recipes.items():
            for target in built_targets(text):
                checked += 1
                with self.subTest(recipe=str(path), target=target):
                    self.assertTrue(target in self.targets | BUILTIN_TARGETS,
                                    f"{path} builds {target}, which no CMake file defines")
        self.assertGreater(checked, 0)

    def test_recipes_run_tests_that_exist(self):
        checked = 0
        for path, text in self.recipes.items():
            for name in selected_tests(text):
                checked += 1
                with self.subTest(recipe=str(path), test=name):
                    self.assertTrue(name in self.tests,
                                    f"{path} runs {name}, which no CMake file defines")
        self.assertGreater(checked, 0)

    def test_a_target_list_computed_by_the_recipe_is_not_a_name(self):
        self.assertEqual(list(built_targets("cmake --build b --target $targets faifoctl")),
                         ["faifoctl"])

    def test_the_linux_package_recipe_is_read(self):
        recipe = self.recipes[Path("packaging/linux/build-desktop.sh")]
        self.assertLessEqual({"faifocode_pro", "faifoengine", "faifoctl", "faifocode_linux_packages"},
                             set(built_targets(recipe)))
        self.assertIn("faifocode_production_control_tests", set(selected_tests(recipe)))

    def test_linux_recipes_use_the_installed_executable_name(self):
        desktop = (ROOT / "apps/desktop/CMakeLists.txt").read_text(encoding="utf-8")
        name = re.search(r'else\(\)\s*set\(faifocode_pro_output_name "([^"]+)"\)', desktop).group(1)
        linux = ROOT / "packaging/linux"
        for recipe, reference in (("run-desktop.sh", f'exec "$prefix/bin/{name}"'),
                                  ("smoke-desktop.sh", f'"$prefix/bin/{name}"'),
                                  ("build-packages.py", f'"bin/{name}"'),
                                  ("faifocode-pro.desktop", f"Exec={name} ")):
            with self.subTest(recipe=recipe):
                self.assertIn(reference, (linux / recipe).read_text(encoding="utf-8"))

    def test_a_renamed_target_is_found(self):
        targets, tests = defined_names(
            "qt_add_executable(app_new WIN32 main.cpp)\n"
            "# add_executable(commented main.cpp)\n"
            "function(add_checked target)\n  add_executable(${target} ${ARGN})\n"
            "  add_test(NAME ${target} COMMAND ${target})\nendfunction()\n"
            "add_checked(app_tests test.cpp)\n")
        self.assertEqual(targets, {"app_new", "app_tests"})
        self.assertEqual(tests, {"app_tests"})
        recipe = ("nice cmake --build out --parallel 3 --target \\\n  app_old app_tests && echo done\n"
                  "ctest --test-dir out \\\n  -R '^app_(tests|gone)$'\n")
        self.assertEqual(set(built_targets(recipe)) - targets, {"app_old"})
        self.assertEqual(set(selected_tests(recipe)) - tests, {"app_gone"})
        self.assertEqual(alternatives("a_(b|c(d|e)f)_t"), {"a_b_t", "a_cdf_t", "a_cef_t"})


if __name__ == "__main__":
    unittest.main()
