// A generic type conforms as its declaration says: `extension Box: Sendable where T: Sendable`
// (Box<Int> yes, Box<NS> no), `struct Free<T>: @unchecked Sendable` (any); `[Int]` by Array's.
final class NS {}
struct Box<T> { var v: T }
extension Box: Sendable where T: Sendable {}
struct Free<T>: @unchecked Sendable { var v: T }
nonisolated(unsafe) let a: [Int] = []
nonisolated(unsafe) let b: [NS] = []
nonisolated(unsafe) let c: Box<Int> = Box(v: 1)
nonisolated(unsafe) let d: Box<NS> = Box(v: NS())
nonisolated(unsafe) let e: Free<NS> = Free(v: NS())
