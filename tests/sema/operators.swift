// Operators nothing declares, and used before or after what they apply to while none is so.
prefix operator √
postfix operator ^^^
prefix func √(_ x: Int) -> Int { x }

func f() {
  var x = 1
  x++                   // cannot find '++'; did you mean '+= 1'
  x--                   // cannot find '--'
  let a = 1
  _ = a^^               // cannot find '^^'
  _ = a+                // not a postfix unary operator
  _ = <a                // not a prefix unary operator
  _ = √a
  _ = -a
  _ = a + 1
  _ = 0...
  _ = ...5
}
