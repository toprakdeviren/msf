// a postfix operator (`i...`) applied to what is before it; a prefix one (`...i`) and a postfix
// one of one name are told apart by their declarations' words (`fixity`)
func g(i: Int) {
  let r = i...
  _ = r.nothing
  let p = ...i
  _ = p.nothing
}
