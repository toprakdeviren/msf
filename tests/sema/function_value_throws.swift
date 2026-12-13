// a value of a throwing function type called throws (its type's own word, `in type own`): an
// optional one's too (`f?()`); a function taking a throwing one does not (`k({})`)
func g(f: (() throws -> Void)?, h: () throws -> Void, k: (() throws -> Void) -> Int) {
  f?()
  h()
  _ = k({})
}
