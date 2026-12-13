// Availability: platform version, obsoleted, unavailable, deprecated (message, renamed), #available, language
@available(macOS 99, *) func new1() {}
@available(macOS, obsoleted: 10.15) func old1() {}
@available(macOS, unavailable) func un1() {}
@available(macOS, deprecated: 10.15) func dep1() {}
@available(macOS, deprecated: 10.15, message: "use x") func dep2() {}
@available(swift, obsoleted: 4.0) func sw1() {}
@available(swift, introduced: 99) func sw2() {}
@available(iOS 99, *) func ios1() {}
@available(macOS, introduced: 99) func new2() {}
@available(*, deprecated, renamed: "z") func ren() {}
@available(macOS, unavailable, message: "no") func un2() {}
func use() {
  new1(); old1(); un1(); dep1(); dep2(); sw1(); sw2(); ios1(); new2(); ren(); un2()
  if #available(macOS 99, *) { new1(); new2() }
  guard #available(macOS 99, *) else { return }
  new1()
}
@available(macOS 99, *) func inside() { new1() }
@available(macOS 99, *) struct NewT {}
func t(_ x: NewT) {}
@available(macOS, deprecated: 10.15) struct DT { static func m() {} ; func n() { DT.m(); dep1() } }
@available(macOS, unavailable) func un3() { un1() }
