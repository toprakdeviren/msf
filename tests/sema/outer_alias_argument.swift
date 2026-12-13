// A member type written with its outer's arguments, an alias of one of them (`Box<K, V>.Key`,
// `typealias Key = K`): the argument it stands for, as `K` written alone says
struct Box<K, V> {
  typealias Key = K
  func get(_ k: Box<K, V>.Key) -> Int { 0 }
}
enum CK: String, CodingKey { case a }
func use(_ b: Box<CK, Int>, _ d: KeyedDecodingContainer<CK>) throws {
  let x = b.get(.a)
  let y = try d.decode(Int.self, forKey: .a)
  let bad = b.get(3)
}
