struct S {}
func f<T: Decodable>(_ t: T.Type) {}
func h<T: Decodable>(_ t: T) {}
func g() { f(S.self); h(S()) }
