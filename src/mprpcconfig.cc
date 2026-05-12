#include "mprpcconfig.h"
#include <iostream>
#include <fstream>
std::string MprpcConfig::Load(const std::string& key)
{
    // 在configMap_中查找key对应的value并返回
    // 如果没有找到key，返回空字符串
    auto it = configMap_.find(key);
    if (it != configMap_.end())
    {
        return it->second;
    }
    return "";
}
void skip_space(std::string& str)
{
    size_t start = str.find_first_not_of(" ");
    if (start != std::string::npos)
    {
        str = str.substr(start);
    }
    size_t end = str.find_last_not_of(" ");
    if (end != std::string::npos)
    {
        str = str.substr(0, end + 1);
    }
}

void MprpcConfig::LoadConfigFile(const char* config_file)
{
    // 解析加载配置文件
    // 将解析的配置项存储到configMap_中
    FILE* pf = fopen(config_file, "r");
    if(pf == nullptr)
    {
        std::cout << "config file: " << config_file << " is not exist!" << std::endl;
        exit(EXIT_FAILURE);
    }
    while (!feof(pf))
    {
        char buf[512] = {0};
        fgets(buf, 512, pf);
        std::string read_buf(buf);
        skip_space(read_buf);
        if(read_buf[0] == '#' || read_buf.empty())
        {
            continue;
        }
        int idx = read_buf.find('=');
        if(idx == -1)
        {
            continue;
        }
        std::string key = read_buf.substr(0, idx);
        int end_idx = read_buf.find('\n', idx);
        std::string value = read_buf.substr(idx + 1, end_idx - idx - 1);
        // 去掉key和value的空格
        skip_space(key);
        skip_space(value);
        configMap_[key] = value;
    }
    fclose(pf);
}

