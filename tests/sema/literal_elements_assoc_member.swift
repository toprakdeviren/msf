// A member whose result is an associated type of a collection whose elements are still literals
// (`[1, 2].makeIterator()`) is not taken as what its place expects before its elements are known;
// swiftc spells `indices`' type `Range<Array<Int>.Index>` (aka `Range<Int>`), so it is not an error case here
let arr = [1, 2]
let b: String = arr.makeIterator()
let ok1: Range<Int> = arr.indices
var it = arr.makeIterator()
let n = it.next()
let ok2 = arr.indices.count
for i in arr.indices { _ = i }
let ok3: [Int] = Array(arr.indices)
let ok4 = arr.indices.map { $0 * 2 }
let ok5: Int = arr.startIndex
let ok6: IndexingIterator<[Int]> = arr.makeIterator()
let strs = ["a", "b"]
let ok7: Range<Int> = strs.indices
let ok8 = [1.5, 2.5].indices.last
let ok9 = [[1], [2]].indices
_ = (n, ok1, ok2, ok3, ok4, ok5, ok6, ok7, ok8, ok9)
