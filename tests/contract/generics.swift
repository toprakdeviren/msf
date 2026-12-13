struct Box<T> {
  var value: T
  func get() -> T { value }
  func map<U>(_ f: (T) -> U) -> Box<U> { Box<U>(value: f(value)) }
}
extension Box {
  func again() -> T { get() }
}
func outer<T>(_ x: T) -> [T] { [x, x] }
let b = Box(value: 1).map { "\($0)" }
