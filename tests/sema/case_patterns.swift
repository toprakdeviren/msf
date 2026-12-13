enum E { case first(Int), pair(Int, String) }
func f(_ e: E) {
  switch e {
  case .first(let i): print(i)
  case let .pair(a, b): print(a, b)
  }
  if case .pair(let x, _) = e { print(x) }
}
enum Either<L, R> { case left(L), right(R) }
struct S<A: Collection> {
  typealias Index = Either<A.Index, Int>
  func f(_ p: Index) { switch p { case .left(let i): print(i); case .right(let r): print(r) } }
}
enum J { case unexpected(context: String? = nil, at: Int), done }
let j = J.unexpected(at: 1)
func k(_ e: E) -> String { if case .first(let i) = e { return i }; return "" }
