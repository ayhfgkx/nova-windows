// 导入词库生成插件 ID：每个参数（文件名去掉扩展名）打印一行 ID。和 dict_id.cpp 对拍（run.sh）。
import Foundation

@main
struct DictIDCheck {
  static func main() {
    for stem in CommandLine.arguments.dropFirst() {
      print(NovaDictImporter.makePluginID(stem: stem))
    }
  }
}
