// no name after func: swiftc reports it and drops the declaration; a keyword or a number as the
// name
struct A {
  public func
  var x = 1
  func var() {}
  func
  func 1() {}
}
func
