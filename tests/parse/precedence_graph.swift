precedencegroup LowerMiddle {
  higherThan: AdditionPrecedence
  lowerThan: MultiplicationPrecedence
}
precedencegroup Middle {
  higherThan: LowerMiddle
  lowerThan: MultiplicationPrecedence
}
precedencegroup UpperMiddle {
  higherThan: Middle
  lowerThan: MultiplicationPrecedence
}
infix operator <+>: LowerMiddle
infix operator <*>: Middle
infix operator <^>: UpperMiddle

let x = a <*> b <^> c
let y = a <^> b <*> c
