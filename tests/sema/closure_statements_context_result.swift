// A closure of statements given to a call: its result is the parameter's (`() -> Q?`), not
// its first `return`'s (Q), so a later `return` of a `Q?` converts.
struct Q { init(int64 v: Int64) {}; init?(decimalString s: String) { return nil } }
func run(_ c: Int, _ q: () -> Q?, _ fallback: () -> String) -> String { "" }
func fmt<V: BinaryInteger>(_ c: Int, _ v: V) -> String {
  return run(c, {
    if let i = Int64(exactly: v) { return Q(int64: i) }
    return Q(decimalString: "\(v)")
  }, { "\(v)" })
}
