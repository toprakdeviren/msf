func g(_ p: UnsafePointer<UInt8>?) -> Int32 { 0 }
let a: [UInt8] = [1]
let h = a.withUnsafeBufferPointer { g($0.baseAddress) }
func run<R>(_ f: () -> R) -> R { f() }
let k = run { g(nil) }
