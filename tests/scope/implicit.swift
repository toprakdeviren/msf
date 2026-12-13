// `.red`: a member of the type its place expects (contextual, expects)
enum Color { case red, green }
enum Mode { case on, off }
func pick(c: Color, o: Color?, m: Mode, flag: Bool) -> Color {
  let a: Color = .red
  var b: Color? = .green
  b = .red
  if c == .red && m != .off { }
  if o == .green { }
  switch m { case .on: break; case .off: break }
  let t: Mode = flag ? .on : .off
  _ = (a, b, t)
  return .green
}
