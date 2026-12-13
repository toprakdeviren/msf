// A subscript on the right of a case pattern (`if case .str(let t) = v[0]`): its argument is not
// the pattern's, and a label the pattern gives (any) is no name to look up as a key path's.
enum V { case str(String), n(Int) }
func f(_ v: [V]) -> Int {
  if case .str(let t) = v[0] { return t.count }
  return 0
}
