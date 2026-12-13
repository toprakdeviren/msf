// A member used with no `self.` in a closure that escapes (spec/swift/sema `closures`,
// `implicit_self`).
func keep(_ f: @escaping () -> Void) {}
func run(_ f: () -> Void) { f() }
func labeled(now: () -> Void, later: @escaping () -> Void) {}

class C {
  var x = 0
  static var shared = 0
  func m() {}

  func uses() {
    keep { _ = x }                   // property: explicit self
    keep { m() }                     // method: explicit self
    keep { _ = self.x }
    run { _ = x }
    keep { [self] in _ = x }
    keep { [weak self] in
      guard let self else { return }
      _ = x
    }
    keep { [weak self] in _ = self?.x }
    keep { [unowned self] in _ = x }
    labeled(now: { _ = x }, later: { _ = x })   // the later one
    let k = { _ = x }                // kept: a value
    _ = k
    { _ = x }()
    run { keep { _ = x } }           // the inner one escapes
    keep { [v = x] in _ = v }
    Task { _ = x }
  }

  static func s() {
    keep { _ = shared }
  }
}

struct S {
  var x = 0
  func uses() {
    keep { _ = x }
  }
}
