// Extension rules, recursive enums, using a type as a value (matching swiftc; excluding warnings)
struct S {}
extension S { var x = 1; static var y = 2; var z: Int { 1 } ; let w: Int }
protocol P {}
extension P: Equatable {}
enum G { case a }
public extension S: P {}
private extension S: CustomStringConvertible { var description: String { "" } }
enum E { case a(E), b }
indirect enum E2 { case a(E2) }
enum E3 { indirect case a(E3) }
enum E4 { case a(E4?) }
enum E5 { case a([E5]) }
let a1 = [Int]
let b1 = [String: Int]
let c1 = ([Int])
func ff(_ t: Any.Type) {}
ff(Int)
let e1 = Int.self
let g1 = [Int]()
let x: Any = 1
let h1 = x is Int
@MainActor func m() {}
let k1 = \String.count
struct SS<T> { func z() -> T.Type { T.self } }
let mm = MemoryLayout<Int>.size
