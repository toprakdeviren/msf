final class C {
  var n = 0
  func d() -> LazyMapSequence<[Int], Int> { [1].lazy.map { n + $0 } }
  func e() -> [Int] { [1].map { n + $0 } }
  func f() -> [Int] { [1].lazy.filter { $0 > n }.map { $0 } }
}
