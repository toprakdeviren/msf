// a literal where a type parameter is that no constraint of lets be one
func back<T>(_ x: T) -> T { return 1 }
func back2<T>(_ x: T) { let y: T = 1; _ = y }
func back3<T>(_ x: T) -> T { return "a" }
func ok<T: ExpressibleByIntegerLiteral>(_ x: T) -> T { return 1 }
extension Array where Element == Int { func z() -> Element { 1 } }
func ok2<T>(_ x: T) -> T where T: ExpressibleByIntegerLiteral { 1 }
