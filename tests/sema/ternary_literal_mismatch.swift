// The branches of `c ? a : b` that are both literals no one type fits: reported at the first one.
func f(_ c: Bool) {
  let a = c ? "a" : 1
  let b = c ? 1 : "a"
  let d = c ? true : 1
  let ok1 = c ? 1 : 2.5
  let ok2 = c ? "a" : "b"
  let ok3 = c ? 1 : nil
  let ok4: Double = c ? 1 : 2
  let ok5: Character = c ? "a" : "b"
  print(a, b, d, ok1, ok2, ok3, ok4, ok5)
}
