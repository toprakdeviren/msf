// a nested type called on its outer type: not its protocols' associated type of the name
func f() {
  let a: Int = Substring.UnicodeScalarView()
  let b: Int = String.Index(utf16Offset: 0, in: "")
  let c: Int = String.UnicodeScalarView()
  _ = (a, b, c)
}
