import fs from "node:fs";
import path from "node:path";

// Whether child is parent or lies inside it. `flavour` is path, path.win32 or path.posix.
export function pathContains(parent, child, flavour = path) {
  const relative = flavour.relative(parent, child);
  // Windows has no relative path between two drives and returns child as an absolute path.
  if (flavour.isAbsolute(relative)) return false;
  return relative !== ".." && !relative.startsWith(`..${flavour.sep}`);
}

// Why packaging must not delete and replace `out`, or null when it may. Every directory is
// compared both as written and as the file system resolves it: a junction or symbolic link at
// or above `out` can lead to a parent of the repository that its spelling does not show.
export function outputRefusal(
  out,
  { repository, home, others = [] },
  { flavour = path, realpath = fs.realpathSync.native } = {},
) {
  const forms = (directory) => {
    const written = flavour.resolve(directory);
    try {
      return [written, realpath(written)];
    } catch (error) {
      // Nothing is there to delete. Any other failure leaves the target unknown: give up.
      if (error.code === "ENOENT") return [written];
      throw error;
    }
  };
  const targets = forms(out);
  const same = (a, b) => flavour.relative(a, b) === "";
  const exact = [repository, home, ...others].flatMap(forms);
  if (targets.some((target) => same(flavour.parse(target).root, target) || exact.some((dir) => same(target, dir)))) {
    return `Refusing to replace --out ${out}`;
  }
  for (const [name, directory] of [["repository", repository], ["home directory", home]]) {
    const inside = forms(directory);
    if (targets.some((target) => inside.some((dir) => pathContains(target, dir, flavour)))) {
      return `--out ${out} contains the ${name}`;
    }
  }
  return null;
}
