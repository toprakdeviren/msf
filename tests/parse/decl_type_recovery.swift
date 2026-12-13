// a declaration's type with half an array or dictionary type after it: swiftc's diagnostics

struct A {
  let y: Int]
  var z: [Int]]
  var d: String: Int]
  var e: String: Int = [:]
  func f() -> Int] { 1 }
  subscript(i: Int) -> Int] { 1 }
}
for x: Int] in [1] {}
