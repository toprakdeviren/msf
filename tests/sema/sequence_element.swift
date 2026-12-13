struct It: IteratorProtocol { mutating func next() -> String? { nil } }
struct Sq: Sequence { func makeIterator() -> It { It() } }
for x in Sq() { let y: Int = x }
