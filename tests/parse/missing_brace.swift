// a statement's '{' left out, a list's ',' at a line's end, a switch at the file's end:
// swiftc's diagnostics, line and column
func f(x: Int, xs: [Int]) {
    if x > 0 print(1) {
    }
    guard x > 0 {
        return
    }
    for y in xs print(y) {
    }
    if x > 0 {
    } else print(1)
    let y = if x > 0 1 else 2
    while x > 0 print(x) {
    }
    g(x, y
      x)
}
func h(x: Int) {
    case 1: print(x)
}
struct S {
  var v: Int {
    get {
      switch 1 {
      case 1:
        return 1
