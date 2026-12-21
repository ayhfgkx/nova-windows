// 导入词库生成插件 ID：每个参数（文件名去掉扩展名）打印一行 ID。和
// dict_id.swift 对拍（run.sh）。
#include "NovaDictImport.h"

#include <cstdio>

int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i)
    std::printf("%s\n",
                nova_plugins::dict_detail::make_plugin_id(argv[i]).c_str());
  return 0;
}
