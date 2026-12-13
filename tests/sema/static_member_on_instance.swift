struct S { static var shared = S(); var x = 1; static let k = 2 }
func f(_ s: S) {
  _ = \S.shared
  _ = \S.k
  _ = s.shared
  _ = s.k
  let p: KeyPath<S, Int> = \.k
  _ = p
}
struct S2 {
  static var shared = S2(); var x = 1
  func m() { _ = self.x; _ = Self.shared; _ = S2.shared }
  static func n() { _ = self.shared; _ = shared }
}
class C2 { class var cv: Int { 1 }; func m() -> Int { type(of: self).cv } }
