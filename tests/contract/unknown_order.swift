// A step that fails leaves its result not known (sema.h: a value's type, not a guess). In both
// orders of the constraints:
// - failed first, then a place: not the place's type (`return nosuchValue.count` is no Int,
//   `x` no Int, `y` no Int after `y = 5`);
// - told first, then failed: the type the place told is kept (`.nosuch` is an E), and the step's
//   failure is its decision's (`decide … none`): a back end sees it was not resolved.
// A declaration not known is not told by its uses either (`takes(&d)`: no [UInt8]).
enum E { case a }
func first() -> Int { return nosuchValue.count }
func second() -> Int { let x = nosuch(); return x }
func third() { var y = nosuch(); y = 5; _ = y }
let e: E = .nosuch
func takes(_ a: inout [UInt8]) {}
func make<T>() -> T { fatalError() }
func fourth() { var d = make(); takes(&d) }   // T not inferred: d no [UInt8]
