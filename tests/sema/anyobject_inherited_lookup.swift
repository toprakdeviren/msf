// A class conforming to a protocol that inherits `AnyObject` (found nowhere: the compiler's own,
// a `top` type): its members are all known, so a name in it is found outside (`Timer` here),
// not "maybe a member of AnyObject". Not knowing it, `timer = t` made t a `Timer?`.
final class Timer {
  init(deadline: UInt64, fire: @escaping () -> Void) {}
}
enum Loop { static func add(_ t: Timer) {} }
public protocol SourceProtocol: AnyObject {}
public protocol TimerSource: SourceProtocol {}
public final class Source: TimerSource {
  var next: UInt64 = 0
  var timer: Timer?
  func install() {
    let t = Timer(deadline: next) { [unowned self] in self.fired() }
    timer = t
    Loop.add(t)
  }
  func fired() {}
}
