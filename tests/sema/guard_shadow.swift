func f(_ x: Int?) -> Int {
  var j: Int? = x
  guard let j else { return 0 }
  let k = j
  if let x { return x + k }
  return k
}
func h(_ y: Int?) -> String { let y2 = y; guard let y2 else { return "" }; let s: String = y2; return s }
