// A sequence whose Element is a tuple alias: `(key: Key, value: Value)`,
// `(offset: Int, element: Base.Element)` through EnumeratedSequence.Iterator.
func f(_ d: [String: Int]) {
  for (k, v) in d {
    let a: Int = k
    let b: String = v
  }
}

func g(_ sc: [UInt32]) -> [UInt8] {
  var out: [UInt8] = []
  for (i, c) in sc.enumerated() {
    let n: Int = i
    let w: UInt32 = c
    out.append(UInt8(w) &+ UInt8(n))
  }
  return out
}

func h<K, V>(_ d: [K: V]) -> [K] {
  var keys: [K] = []
  for (k, _) in d { keys.append(k) }
  return keys
}
