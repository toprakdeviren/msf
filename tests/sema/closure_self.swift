// Implicit self in closures: weak+unwrap applies only to its own closure; inner escaping closure of [self] warns
func keep(_ f: @escaping () -> Int) {}
final class C {
  var n = 0
  func a() { keep { [self] in keep { n } ; return n } }
  func b() { keep { [weak self] in guard let self else { return 0 }; return n } }
  func c() { keep { [weak self] in guard let self else { return 0 }; keep { n }; return 0 } }
  func d() { keep { n } }
}
