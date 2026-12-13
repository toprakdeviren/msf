// a case pattern's argument list broken: the switch case's : and the condition's = left out
func t(x: E) {
  if case let .a(v = x {
    print(v)
  }
  print(0)
}
func u(x: E) {
  switch x {
  case .b(let value:
    print(value)
  default:
    break
  }
}
enum N {
#if os(iOS)
  case cellular(Int)
#endif
}
