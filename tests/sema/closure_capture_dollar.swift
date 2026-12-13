// `$0` in a closure whose head has only a capture list (`[weak self] in`): declared, as in one
// with no head (`implicit numbered "$" in Closure unless ClosureHead having ClosureParam`).
final class C {
  var v = 0
  func f(_ xs: [Int]) -> [Int] { xs.map { [weak self] in $0 + (self?.v ?? 0) } }
}
