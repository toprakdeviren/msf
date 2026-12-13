// An array without `&` where a pointer that does not change what it points to is
// (`pointer … readonly`): a pointer of its element; a mutable one takes `&a` only.
import CoreFoundation
func f(_ a: [UInt8]) -> CFData? { CFDataCreate(nil, a, a.count) }
func g(_ p: UnsafeMutablePointer<UInt8>, _ sv: [UInt8]) { p.update(from: sv, count: 2) }
func h(_ p: UnsafePointer<UInt8>?) {}
func k(_ a: [UInt8]) { h(a) }
func raw(_ p: UnsafeRawPointer) {}
func r(_ a: [Double]) { raw(a) }
func m(_ q: UnsafeMutablePointer<UInt8>) {}
func bad(_ a: [UInt8]) { m(a) }
