// An operator whose operands are literals takes its place's type (the literals'
// defaults are a guess); a literal assigned later takes the declaration's type.
let k: Float = 0.7 * 0.7
let m: UInt64 = 1 << 48
let n: UInt32? = 3 + 4
let p: Float = 0.5 * 0.5 + 1

func f(_ t: Double) -> Double {
  var x = t * 2
  if x.isNaN { x = 0 }
  return x
}

func g(_ w: UInt32) -> UInt32 {
  var st = (w >> 20) & 0xF
  st = 1
  return st
}

let bad: String = 1 + 2
