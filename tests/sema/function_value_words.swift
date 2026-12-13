// A function declared by name, or a member of the standard library, is a value with the words
// its parameters are written with around their types (`inout`, `...`) and the effects it has
// (`rethrows` throws): where another function type is expected it is not the same type.
func twice(_ x: inout Int) {}
func total(_ xs: Int...) {}
let notInout: (Int) -> Void = twice
let notVariadic: ([Int]) -> Void = total
let notMany: (Int) -> Void = total
let variadic: (Int...) -> Void = total
let marked: (inout Int) -> Void = twice
let xs = [1, 2]
let compact: ((Int) -> Int?) -> [Int] = xs.compactMap
let mapped: ((Int) -> Int) -> [Int] = xs.map
struct S { func r(_ f: () throws -> Int) rethrows -> Int { try f() } }
let method: (() -> Int) -> Int = S().r
let many: (Int...) -> Void = { _ in }
let one: ([Int]) -> Void = many
