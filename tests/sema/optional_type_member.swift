// A member of an optional type written in the expression (`P?.none`: `?` after a type is the optional
// type, not optional chaining), and of a generic type's enum case: the type with its arguments
func null<T>(_: T.Type) -> UnsafeMutablePointer<T> {
  unsafeBitCast(UnsafeMutablePointer<T>?.none, to: UnsafeMutablePointer<T>.self)
}
enum Maybe<T> { case nothing; case just(T) }
func use() {
  let a: Int? = Int?.none
  let b: Int? = Int?.some(3)
  let c: [Int]? = [Int]?.none
  let d: Maybe<Int> = Maybe<Int>.nothing
  let e: Maybe<Int> = Maybe<Int>.just(1)
  let bad: String = Int?.none
  let worse: String = Maybe<Int>.nothing
}
