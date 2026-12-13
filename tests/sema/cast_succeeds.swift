import Foundation
struct NH {}
protocol Q {}
struct QS: Q {}
final class FQ: Q {}
protocol Box { var e: NSError { get } }
extension NSError: Box { var e: NSError { self } }
protocol Other {}
func f<T, H: Hashable>(_ o: Any, _ t: T, _ h: H, _ ob: AnyObject, _ ah: AnyHashable, _ e: any Error,
                       _ q: any Q, _ nh: NH) {
  _ = o as? AnyObject
  _ = o as? AnyHashable
  _ = o as? Any
  _ = t as? AnyHashable
  _ = h as? AnyHashable
  _ = t as? Any
  _ = ob as? NSObject
  _ = ah as? Int
  _ = 3 as? AnyHashable
  _ = NSObject() as? AnyObject
  _ = e as? NSError
  _ = e as? CocoaError
  _ = [1] as? [Any]
  _ = [1] as? [Int]
  _ = nh as? AnyHashable
  _ = nh as? Any
  _ = QS() as? any Q
  _ = q as? QS
  _ = 3 as? Int?
  _ = e as? any Error
  _ = FQ() as? any Q
}
extension Error {
  var d: String {
    if let b = self as? Box { return b.e.localizedDescription }
    if let o = self as? Other { _ = o }
    return ""
  }
}
