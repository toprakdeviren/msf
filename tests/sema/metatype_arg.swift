func dec<T>(_ t: T.Type) -> T { fatalError() }
let x: String = dec(Int.self)
struct D { func decode<T: Decodable>(_ t: T.Type, forKey k: String) -> T { fatalError() } }
let y: Int = D().decode(String.self, forKey: "a")
let z: Int.Type = Int.self
