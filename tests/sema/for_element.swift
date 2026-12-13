for x in [1, 2.5] { let d: Double = x; _ = d }
for x in 0..<3 { let d: Int = x; _ = d }
for c in "abc" { let d: Character = c; _ = d }
let dict = ["a": 1]
for (k, v) in dict { let s: String = k; let i: Int = v; _ = (s, i) }
for e in dict { let p: (key: String, value: Int) = e; _ = p }
let xs: [UInt8] = [1]
for x in xs { let i: UInt8 = x; _ = i }
for x in [1, 2] as [Double] { let d: Double = x; _ = d }
for x in Set([1]) { let i: Int = x; _ = i }
for x in [1, 2] { let s: String = x; _ = s }
