// False-positive guards: members accepted by swiftc
struct NE {}
struct B1: Equatable { var a: AnyHashable; var b: [AnyHashable: Int] }
struct B2: Equatable { var y = 1 { didSet {} } }
struct B3: Equatable { var y: NE { NE() }; var z: Int { get { 1 } } }
struct B4: Equatable { var (a, b) = (1, 2) }
struct B5: Equatable { var (a, b): (Int, Int) }
struct B6: Equatable { var (a, _) = (1, NE()) }
struct B7: Equatable { var d: Int = { let (x, y) = (NE(), 1); _ = x; return y }() }
struct B8<T: AnyObject & Equatable>: Equatable { var a: T }
struct B9<T: Equatable>: Equatable { var a: T }
