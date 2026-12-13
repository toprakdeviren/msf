func g<T: FixedWidthInteger>(_ a: [T]) -> T { a[0] }
let r: String = g([0, 1])
let s: UInt8 = g([0, 1])
let t: Double = g([0, 1])
func h<T: Numeric>(_ a: T) -> T { a }
let u: Double = h(1)
let v: String = h(1)
let w = g([1, 2])
func sum(_ v: [Float]) -> Float { v.reduce(0, +) }
let x: Float = max(1, 2)
