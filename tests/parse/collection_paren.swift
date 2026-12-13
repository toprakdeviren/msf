// a collection literal closed by a ) on its line: swiftc reports the separator and a missing
// element (a key in a dictionary) and skips to the ], the block end or a declaration
func t() {
  f(g(rows: [7, 5]), [5: 0.0, 6: 0.04, 7: 0.08)
  let a = [1, 2, 3)
  let d = [1: 2)
}
