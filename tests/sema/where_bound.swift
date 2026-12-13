func f<T>(_ x: T) -> Int where T: Collection { x.count }
func g<T: Collection>(_ x: T) -> Int { x.count }
struct B<E> where E: Collection { var e: E; func n() -> Int { e.count } }
func h<T>(_ x: T) -> String where T: Collection { x.count }
