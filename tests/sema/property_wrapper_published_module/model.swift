import Combine
final class Model {
    @Published var count = 1
    @Published var name: String = ""
    @Published var items: [Int] = []
}
