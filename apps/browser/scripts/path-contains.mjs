import path from "node:path";

// Whether child is parent or lies inside it. `flavour` is path, path.win32 or path.posix.
export function pathContains(parent, child, flavour = path) {
  const relative = flavour.relative(parent, child);
  // Windows has no relative path between two drives and returns child as an absolute path.
  if (flavour.isAbsolute(relative)) return false;
  return relative !== ".." && !relative.startsWith(`..${flavour.sep}`);
}
