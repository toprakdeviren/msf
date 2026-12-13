let t: (x: Int) = 1
func f(_ a: (x: Int)) {}
let g: (x: Int) -> Int = { $0 }
func h() { let z: (x: Int)? = nil; _ = z }
enum E9 { case a(x: Int) }
let f9: () -> (x: Int) = { fatalError() }
func g9(_ h: (x: Int)) {}
let u9: ((x: Int)) -> Int = { $0.x }
let v9: (Int) -> Int = { $0.x }
let w9: (Int) -> Int = { a in a.x }
