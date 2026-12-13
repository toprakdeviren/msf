func g(_ d: [Double]) -> Double { let s = d.reduce(0, +); return s }
func h(_ d: [Double]) -> Double { d.reduce(0, +) }
func k(_ d: [Int]) -> Int { let s = d.reduce(0, +); return s }
func m(_ d: [Double]) -> Double { let s = d.reduce(0.5, +); return s }
func a() { _ = [1.5].map { f($0) }; _ = [1].map { f($0) } }
func b(_ d: [Double]) { let s = d.reduce(0, -); let p = d.reduce(1, *); _ = (s, p) }
func c(_ d: [Int]) -> Int { d.reduce(0, +) }
func f(_ x: Int) -> Int { x }
func f<T>(_ x: T) -> T { x }
