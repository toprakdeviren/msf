// A file importing the module it belongs to: swiftc warns and ignores the import
import Foundation
import OwnModuleImport

struct Item {
    var value = 1
}
let item = Item()
