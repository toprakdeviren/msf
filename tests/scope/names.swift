// spec/swift/sema over each kind of rule; names.bind: every reference and its declarations
func f(a: Int, _ b: Int, in c: Int, _ protocol: Int) -> Int {
  let d = a + b + c + `protocol`
  if let e = Optional(d), e > 0 { return e }
  guard let g = Optional(d), g > 1 else { return d }
  for (i, x) in [1, 2].enumerated() where x > i { print(i, x, g) }
  let h = { (y: Int) in y + d }
  let k: [Int] = [1].map { $0 + d }
  switch Pick.some(d) {
  case let .some(m): print(m)
  case .none(let n), .other(let n): print(n)
  }
  do { try t() } catch { print(error) }
  do { try t() } catch let failure as Failure { print(failure) } catch {}
  let d2 = d
  do { let d = d2 + later(); print(d) }
  func later() -> Int { d }
  return h(k[0]) + d
}

struct S {
  var count: Int = 0 {
    willSet { print(newValue) }
    didSet { print(oldValue, count) }
  }
  var twice: Int {
    get { count * 2 }
    nonmutating set { print(newValue) }
  }
  var renamed: Int {
    get { 0 }
    set(v) { print(v) }
  }
  func use() { keep { [count, other = twice] in count + other } }
}

extension S {
  func more() -> Int { count + twice + helper() }
}

class Base { func base() {} }
class Sub: Base { func call() { base() } }

func helper() -> Int { 1 }
func keep(_ body: () -> Int) {}
func t() throws {}
enum Pick { case some(Int), none(Int), other(Int) }
struct Failure: Error {}
