// Generic parameter in where clause: counts as used when equated via == with another parameter
func h<T, U>(_ x: T) where T: Sequence, T.Element == U {}
func d<T, U>(_ x: T) where U: Equatable {}
func e<T, U>(_ x: T) where U == Int {}
func k<T, U>(_ x: T) where U: Sequence, U.Element == T {}
protocol FS { associatedtype V }
struct Box<T> { }
extension FS { static func c<Value>(_ v: Int) -> Self where Self == Box<Value> { fatalError() } }
