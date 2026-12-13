// A range pattern of literals takes its subject's type (`65...90` of a UInt8: ClosedRange<UInt8>,
// as `~=`'s known operand says); one no `~=` takes is reported (`"a"..."z"` of an Int).
func f(_ c: UInt8) -> Bool { switch c { case 65...90: return true; default: return false } }
func g(_ c: Int) -> Bool { switch c { case "a"..."z": return true; default: return false } }
