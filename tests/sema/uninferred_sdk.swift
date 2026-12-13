// A type parameter nothing tells, of a library type (`Array()`, `Optional.none`), of a type
// written bare before a member (`Foo.make()`: at the type), of a call alone (`g()`), and of a
// value used by a later statement (each statement is solved on its own).
func f<T>() -> T { fatalError() }
func g<T>() {}
func take<U>(_ value: U) {}
struct Foo<T> {
  init() {}
  static func make() -> Foo<T> { Foo() }
  func gen<U>() -> U { fatalError() }
}

let a = Array()
let b = Set()
let c = Optional.none
let d = Foo.make()
let e = Foo<Int>().gen()
g()
let h = f()
print(h)
let i = f()
take(i)

let fine: [Int] = Array()
let alsoFine: Int? = Optional.none
let typed = Optional<Int>.none
let made: Foo<Int> = Foo.make()
let given = Foo<Int>.make()
var later: Int? = 3
later = Optional.none
let items = Array<Int>()
let more = Array(repeating: 1, count: 2)
