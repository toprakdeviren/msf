// Synthesis checks: Any members, observed properties, tuple-pattern declarations, AnyObject bound
struct NE {}
struct A1: Equatable { var a: Any }
struct A2: Equatable { var a: [Any] }
struct A3: Hashable { var a: Any? }
struct A4: Equatable { var a: AnyObject }
struct A5: Codable { var a: Any }
enum A6: Equatable { case a(Any) }
struct L: Equatable { var y = NE() { didSet {} } }
struct O: Equatable { var y: NE = NE() { willSet {} } }
struct P1: Equatable { var (a, b) = (NE(), 1) }
struct P2: Equatable { var (a, b): (NE, Int) = (NE(), 1) }
struct P3: Equatable { var (a, (b, c)) = (1, (NE(), 3)) }
struct T1<T: AnyObject>: Equatable { var a: T }
struct T2<T>: Equatable where T: AnyObject { var a: T }
