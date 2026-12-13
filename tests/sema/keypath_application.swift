struct S { var a = 1 }
func f(_ s: S, _ kp: KeyPath<S, Int>) -> Int { s[keyPath: kp] }
func g(_ s: S, _ kp: KeyPath<S, Int>) -> String { s[keyPath: kp] }
