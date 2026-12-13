import Combine
import Foundation
// A wrapper with no `wrappedValue` member (`Published`): its value is the parameter of its
// `init(wrappedValue:)`, the twins' types follow from it.
final class Model {
    @Published var count = 1
    @Published var name: String = ""
    @Published var items: [Int] = []
    func f() {
        let a: String = count
        let b: Int = $count
        let c: Int = _count
        let d: Int = name
        let e: Int = $name
        let g: Int = $items
        let h: String = items
        count += 1
        items.append(count)
        $count.sink { v in print(v + 1) }.cancel()
    }
}
func use(model: Model) {
    let a: String = model.count
    let b: Int = model.$count
}
