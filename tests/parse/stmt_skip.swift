// after a statement in error swiftc skips to the next statement keyword, declaration or block
// end (across lines and ;); a stray ) inside braces does not break their pairing
func f() {
  ] x
  foo(1 2)
  let y = 1 )
}
func f() {
  x = 1 ]
  bar(1 2)
  if true { bar(1 2) }
}
func f() {
  ] x; foo(1 2)
  ] y
  @discardableResult func g() -> Int { 1 }
  ] z
  #if X
  foo(1 2)
  #endif
  ] w
  lbl: for i in [1] { foo(1 2) }
}
func f(x: Int) {
  if x > 0 ]
  x + 1
  {
    print(1) )
  } else {
    print(2) )
  }
  print(3) )
}
