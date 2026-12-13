// A function's own type parameter in a metatype parameter (`_ t: T.Type`) is its own, also where
// it is called from a function with a parameter of the same name: the argument tells it
func nf<T>(_ t: T.Type) -> Error { fatalError() }
func a<U>(_ u: U.Type) throws { throw nf(u) }
func b<T>(_ t: T.Type) throws { throw nf(t) }
func c<T>(_ t: T.Type) throws { let e = nf(t); throw e }
func d<T>(_ t: T.Type) -> Error { nf(t) }
func ck<T>(_ t: T.Type) throws {}
func e<T>(_ t: T.Type) throws { try ck(t) }
func f<T>(_ t: T.Type) { _ = ck }
func keys<S>(_ t: S.Type) -> Int { 0 }
protocol P {}
extension P { static var k: Int { keys(Self.self) } }
