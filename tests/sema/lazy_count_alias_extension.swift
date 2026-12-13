// `extension LazyCollection : Collection where Base : Collection` extends a generic typealias of
// LazySequence: its `count` and `isEmpty` are LazySequence's members (not `count(where:)`).
func a(_ l: LazySequence<[Int]>) -> Int { l.count }
func b(_ xs: [Int]) -> Int { xs.lazy.map { $0 + 1 }.count }
func c(_ l: LazyFilterSequence<[Int]>) -> Int { l.count }
func d(_ l: LazySequence<[Int]>) -> Bool { l.isEmpty }
func e(_ l: LazySequence<[Int]>) -> String { l.isEmpty }
