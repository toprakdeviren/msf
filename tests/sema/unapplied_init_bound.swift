// A type's initializer as a value (`map(String.init)`): a candidate whose own parameter's
// constraint the given type does not meet (`init?<T>(codingKey: T) where T: CodingKey`, a
// Substring) is not one; of the rest, the one not generic (`init(_: Substring)`). Later
// statements do not choose it (`parts[1] : nil` would make it a `String?`).
func take(_ key: String) -> Int { key.count }
func keyPath(_ path: String) -> Int {
  let parts = path.split(separator: ".", maxSplits: 1).map(String.init)
  let first = parts[0]
  let rest = parts.count > 1 ? parts[1] : nil
  return take(first) + (rest?.count ?? 0)
}
