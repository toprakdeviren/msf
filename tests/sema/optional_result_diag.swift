// an optional where its wrapped type is expected is reported once what it wraps is known
// (`b`: Int? of `o.map { … }`, its U found after the use's conversion is stepped)
func f(o: Int?) {
  let s: Int = o
  let b = o.map { $0 + 1 }
  let t: Int = b
  _ = (s, t)
}
