import Foundation
class F: NSObject, NSCoding {}
class G: NSObject, NSCopying { func copy(with zone: NSZone? = nil) -> Any { self } }
class H: NSObject, NSCopying {}
class K: NSObject, NSSecureCoding { static var supportsSecureCoding: Bool { true }; func encode(with coder: NSCoder) {}; required init?(coder: NSCoder) {} }
