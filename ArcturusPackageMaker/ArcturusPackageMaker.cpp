#include <iostream>
#include <string>
#include <filesystem>
#include <iomanip>
#include <vector>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <fstream>
#include <memory>
#include <cstring>
#include <queue>
#include <Windows.h>
#include <chrono> // 시간 측정용

#define ENABLE_UNPACK_TEST      (1)
#define ENABLE_PACK_WITH_HASH   (1)

namespace fs = std::filesystem;

std::vector<int> head(65536);
std::vector<int> prev; // 파일 크기에 따라 확장

std::string Basepath = "./pack"; // 원하는 경로로 수정 가능

enum EntryType {
    ENTRY_FILE = 1,
    ENTRY_DIRECTORY = 2
};

struct EntryInfo
{
    bool            isFile;
    std::string     path;
    uint32_t        size;
    uint32_t        offset;
    uint32_t        compressedSize;
};

#if ENABLE_PACK_WITH_HASH

// 2바이트 해시 함수 (가장 빠르고 충돌이 적절함)
inline int GetHash(const unsigned char* p) {
    return ((p[0] << 8) | p[1]) & 0x7FFF;
}

int FindMatchOptimized( const unsigned char* data, int curpos, int dataLen, int& distance,
                        const std::vector<int>& head, const std::vector<int>& prev)
{
    if (curpos + 2 >= dataLen) return 0;

    int bestLen = 0;
    int bestDist = 0;

    // 현재 위치의 해시값을 통해 과거의 동일한 패턴 위치를 바로 찾음
    int h = GetHash(&data[curpos]);
    int matchPos = head[h];

    // 해시 체인을 따라가며 검사 (전수 조사가 아닌 '후보'만 검사)
    while (matchPos != -1) {
        int d = curpos - matchPos;
        if (d > 4095) break; // 윈도우 크기 제한

        if (d >= 2) {
            // 엔진 특유의 규칙: 길이는 거리(d) 혹은 17 중 작은 값으로 제한
            int limit = (d < 17) ? d : 17;

            // 이미 찾은 bestLen보다 limit이 작거나 같으면 더 검사할 필요 없음
            if (limit > bestLen) {
                // 첫 2바이트는 해시로 이미 일치함이 보장되므로 3바이트째부터 비교
                int len = 2;
                while (len < limit && (curpos + len < dataLen) &&
                    data[matchPos + len] == data[curpos + len]) {
                    len++;
                }

                // 더 긴 길이를 찾았을 때만 갱신 (가까운 거리 우선 유지)
                if (len > bestLen) {
                    bestLen = len;
                    bestDist = d;
                    if (bestLen == 17) break; // 최대 길이면 즉시 종료
                }
            }
        }
        // 다음으로 가까운 과거 위치로 이동
        matchPos = prev[matchPos & 0x7FFF];
    }

    if (bestLen >= 2) {
        distance = bestDist;
        return bestLen;
    }
    return 0;
}


int PackData(unsigned char* source, int sourceLen, unsigned char* dest)
{
    // 1. 힙 메모리에 링크드 리스트 인덱스 생성
    // head: 각 2바이트 패턴의 가장 최근 위치
    // prev: 이전 동일 패턴 위치 (체인)    
    if (prev.size() < (size_t)sourceLen) prev.resize(sourceLen);

    // -1로 초기화 (memset이 빨라 std::fill 대신 사용 가능)
    memset(head.data(), -1, 65536 * sizeof(int));
    memset(prev.data(), -1, sourceLen * sizeof(int));

    int curpos = 0, outpos = 0;
    int indexedPos = 0; // 리터럴만 인덱싱하기 위한 포인터

    while (curpos < sourceLen) {
        int flagPos = outpos++;
        unsigned char flag = 0;

        for (int bit = 0; bit < 8; bit++) {
            if (curpos >= sourceLen) break;

            // [논리 유지] 리터럴로 지나온 구간만 체인에 추가
            // (FindMatchFixed가 압축된 데이터를 검색 대상에 넣지 않는 것과 동일한 효과)
            while (indexedPos < curpos) {
                if (indexedPos + 1 < sourceLen) {
                    uint16_t word = (source[indexedPos] << 8) | source[indexedPos + 1];
                    prev[indexedPos] = head[word];
                    head[word] = indexedPos;
                }
                indexedPos++;
            }

            int bestLen = 0;
            int bestDist = 0;

            if (curpos + 1 < sourceLen) {
                uint16_t word = (source[curpos] << 8) | source[curpos + 1];
                int matchPos = head[word];

                // 체인을 따라가며 매치 후보군만 검사
                while (matchPos != -1) {
                    int d = curpos - matchPos;

                    if (d > 4095) break; // 윈도우 밖이면 중단
                    if (d >= 2) {
                        int limit = (d < 17) ? d : 17;
                        
                        // 현재 찾은 bestLen보다 더 길어질 가능성이 있을 때만 정밀 비교
                        if (limit > bestLen && curpos + bestLen < sourceLen &&  source[matchPos + bestLen] == source[curpos + bestLen] )
                        {
                            int len = 2; // 2바이트는 이미 일치함
                            while (len < limit && (curpos + len < sourceLen) &&
                                source[matchPos + len] == source[curpos + len]) {
                                len++;
                            }

                            // [정밀 교정] 더 큰 길이를 찾았을 때만 갱신
                            // (가까운 거리를 먼저 찾으므로 결과 일치 보장)
                            if (len > bestLen) {
                                bestLen = len;
                                bestDist = d;
                                if (bestLen == 17) break;
                            }
                        }
                    }
                    matchPos = prev[matchPos]; // 이전 위치로 이동
                }
            }

            if (bestLen >= 2) {
                flag |= (1 << bit);
                dest[outpos++] = (unsigned char)(bestDist & 0xFF);
                dest[outpos++] = (unsigned char)(((bestLen - 2) << 4) | ((bestDist >> 8) & 0x0F));
                curpos += bestLen;
            }
            else {
                dest[outpos++] = source[curpos++];
            }
        }
        dest[flagPos] = flag;
    }
    return outpos;
}

#endif


// 3. 해제 함수
int UnpackData(unsigned char* inbyte, int packedLen, unsigned char* outbyte, int unpackedLen)
{
    int curpos = 0, outpos = 0;
    while (curpos < packedLen && outpos < unpackedLen)
    {
        unsigned char posbyte = inbyte[curpos++];
        for (int x = 0; x < 8; x++)
        {

            if (!(posbyte & 1)) 
            {
                // Literal
                if (curpos < packedLen) outbyte[outpos++] = inbyte[curpos++];
            }
            else    
            {
                // LZ Reference
                if (curpos + 1 >= packedLen) break;
                int revint = inbyte[curpos++];
                unsigned char lenbyte = inbyte[curpos++];
                revint += (lenbyte & 0x0F) * 256;
                int length = (lenbyte >> 4) + 2;

                for (int y = 0; y < length; y++)
                {
                    if (outpos < unpackedLen)
                    {
                        outbyte[outpos] = outbyte[outpos - revint];
                        outpos++;
                    }
                }
            }
            posbyte >>= 1;
            if (outpos >= unpackedLen) return outpos;
        }
    }
    return outpos;
}

// 4. 디렉토리 순회 함수
// 재귀적으로 디렉토리를 순회하는 핵심 함수
void walkDirectoryInternal(const fs::path& currentDir, const fs::path& rootTarget, std::vector<EntryInfo>& traverseInfo)
{
    if (!fs::exists(currentDir)) return;

    // 1. 현재 디렉토리의 모든 항목을 임시로 담음
    std::vector<fs::directory_entry> entries;
    for (const auto& entry : fs::directory_iterator(currentDir)) {
        entries.push_back(entry);
    }

    // 2. 정렬: 파일을 먼저, 폴더를 나중에 (이름순 정렬 포함)
    sort(entries.begin(), entries.end(), [](const fs::directory_entry& a, const fs::directory_entry& b) {
        bool aDir = a.is_directory();
        bool bDir = b.is_directory();

        if (aDir != bDir) {
            return !aDir; // 파일(false)이 폴더(true)보다 앞에 옴
        }
        return a.path().filename() < b.path().filename(); // 같은 타입이면 이름순
        });

    // 3. 순차 처리
    for (const auto& entry : entries) {
        // 루트(rootTarget) 기준의 상대 경로 계산
        auto relativePath = fs::relative(entry.path(), rootTarget);

        // Windows 환경을 위해 string() 사용 시 CP949 인코딩으로 저장됨
        //std::string pathStr = relativePath.string();
        std::string pathStr = relativePath.u8string();

        if (entry.is_regular_file()) {
            // 파일을 만나면 즉시 추가
            traverseInfo.push_back({ true, pathStr, (uint32_t)fs::file_size(entry.path()) });
        }
        else if (entry.is_directory()) {
            // 폴더를 만나면:
            // 1. 폴더 자체를 먼저 인지(저장)
            traverseInfo.push_back({ false, pathStr, 0 });

            // 2. 그 즉시 폴더 내부로 "Dive" (재귀 호출)
            walkDirectoryInternal(entry.path(), rootTarget, traverseInfo);

            // 3. 재귀가 끝나면 자동으로 돌아와 다음 파일이나 폴더를 처리함
        }
    }
}

void traverseDirectory(const fs::path& target, std::vector<EntryInfo>& traverseInfo)
{
    walkDirectoryInternal(target, target, traverseInfo);
}

bool readData(const std::string& filePath, char* buf, int size)
{
    std::ifstream file(filePath, std::ios::binary);

    if (file.is_open())
    {
        file.read(reinterpret_cast<char*>(buf), size);
        file.close();
        return true;
    }
    return false;
}

void debugTraverseInfo(const std::vector< EntryInfo >& traverseInfo)
{
    std::vector<unsigned char> originalBuf;
    std::vector<unsigned char> packedBuf;
    std::vector<unsigned char> unpackedBuf;


    for (auto i = 0; i < traverseInfo.size(); ++i)
    {
        if (traverseInfo[i].isFile == true)
        {
            // 1. 필요한 크기만큼 버퍼 확장 (이미 충분하면 아무 작업 안 함)
            if (originalBuf.size() < traverseInfo[i].size) {
                originalBuf.resize(traverseInfo[i].size);
            }
            if (unpackedBuf.size() < traverseInfo[i].size) {
                unpackedBuf.resize(traverseInfo[i].size);
            }            

            // 압축 결과물은 최악의 경우 원본보다 커질 수 있으므로 여유있게 할당
            uint32_t maxPackedSize = traverseInfo[i].size * 2 + 1024;
            if (packedBuf.size() < maxPackedSize) {
                packedBuf.resize(maxPackedSize);
            }
            

            std::cout << std::left << "[FILE]        " << std::setw(70) << traverseInfo[i].path << " (" << std::right << std::setw(9) << traverseInfo[i].size << ")";
            
            bool res = readData(Basepath + "/" + traverseInfo[i].path, reinterpret_cast<char*>(originalBuf.data()), traverseInfo[i].size);
            if (res == true)
            {
                // 압축 -> 해제 -> 검증 시퀀스
                int packedLen = PackData(originalBuf.data(), traverseInfo[i].size, packedBuf.data());
                std::cout << std::left << " Ratio : " << std::right << std::setw(4) << (packedLen * 100) / traverseInfo[i].size << "%";


#if ENABLE_UNPACK_TEST                
                int finalLen = UnpackData(packedBuf.data(), packedLen, unpackedBuf.data(), traverseInfo[i].size);

                if (traverseInfo[i].size == finalLen && memcmp(originalBuf.data(), unpackedBuf.data(), traverseInfo[i].size) == 0)
                {
                    std::cout << "  OK " << std::endl;
                }
                else
                {
                    std::cout << "  FAIL " << std::endl;
                    break;
                }                
#else
                std::cout << endl;
#endif
            }
            else
            {
                std::cout << traverseInfo[i].path << " FAIL " << std::endl;
            }
        }
        else
        {
            std::cout << std::left << "[DIRECTORY]   " << std::setw(70) << traverseInfo[i].path << std::endl;
        }
    }
}

void writePakHeader(uint32_t offset, uint32_t entryNum, FILE* fp)
{
    uint8_t magicNumber = 18;

    fwrite(&offset, sizeof(uint32_t), 1, fp);
    fwrite(&entryNum, sizeof(uint32_t), 1, fp);
    fwrite(&magicNumber, sizeof(uint8_t), 1, fp);
}

// UTF-8 -> CP949 변환 함수
#include <windows.h>
std::string Utf8ToCp949(const std::string& utf8Str)
{
    if (utf8Str.empty()) return "";

    // 1. UTF-8 -> UTF-16 (WideChar)
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8Str.c_str(), -1, NULL, 0);
    std::wstring wstr(wlen, 0);
    MultiByteToWideChar(CP_UTF8, 0, utf8Str.c_str(), -1, &wstr[0], wlen);

    // 2. UTF-16 -> CP949 (코드페이지 949)
    int alen = WideCharToMultiByte(949, 0, wstr.c_str(), -1, NULL, 0, NULL, NULL);
    std::string cp949Str(alen, 0);
    WideCharToMultiByte(949, 0, wstr.c_str(), -1, &cp949Str[0], alen, NULL, NULL);

    // null 종료 문자 제거
    if (!cp949Str.empty() && cp949Str.back() == '\0') cp949Str.pop_back();

    return cp949Str;
}


void writeEntrieInfos(std::vector< EntryInfo >& traverseInfo, FILE* fp)
{
    uint8_t type = 0;
    for (auto i = 0; i < traverseInfo.size(); ++i)
    {
        uint8_t nameLength = (uint8_t)traverseInfo[i].path.size();
        uint8_t type = traverseInfo[i].isFile == true ? ENTRY_FILE : ENTRY_DIRECTORY;
        uint32_t offset = traverseInfo[i].offset;
        uint32_t compressed_size = traverseInfo[i].compressedSize;
        uint32_t uncompressed_size = traverseInfo[i].size;
        if (type == ENTRY_DIRECTORY)
        {
            compressed_size = 0;
            uncompressed_size = 0;
        }

        // 윈도우즈의 경로 표기는 \\ 이지만 파일에서는 /로 표기되므로
        // 변환해서 저장하는것이 좋다.
        std::string to_find = "\\";
        std::string to_replace = "/";
        std::string to_write = Utf8ToCp949(traverseInfo[i].path);
        size_t pos = to_write.find(to_find);
        while (pos != std::string::npos) {
            to_write.replace(pos, to_find.length(), to_replace);
            pos = to_write.find(to_find, pos + to_replace.length()); // 찾은 위치 뒤부터 다시 검색
        }

        nameLength = (uint8_t)to_write.length();
        fwrite(&nameLength, sizeof(uint8_t), 1, fp);
        fwrite(&type, sizeof(uint8_t), 1, fp);
        fwrite(&offset, sizeof(uint32_t), 1, fp);
        fwrite(&compressed_size, sizeof(uint32_t), 1, fp);
        fwrite(&uncompressed_size, sizeof(uint32_t), 1, fp);

        fwrite(to_write.c_str(), to_write.length(), 1, fp);

        char dummy = '\0';
        fwrite(&dummy, 1, 1, fp);
    }
}

// 메모리 재사용을 위한 전역 버퍼 (함수 밖)
void makePak(std::vector< EntryInfo >& traverseInfo, std::string outputFile)
{
    FILE* fp = nullptr;
    std::vector<unsigned char> originalBuf;
    std::vector<unsigned char> packedBuf;
    fopen_s(&fp, outputFile.c_str(), "wb");
    if (fp != nullptr)
    {        
        for (auto i = 0; i < traverseInfo.size(); ++i)
        {
            if (traverseInfo[i].isFile == true)
            {
                // 1. 필요한 크기만큼 버퍼 확장 (이미 충분하면 아무 작업 안 함)
                if (originalBuf.size() < traverseInfo[i].size) {
                    originalBuf.resize(traverseInfo[i].size);
                }
                // 압축 결과물은 최악의 경우 원본보다 커질 수 있으므로 여유있게 할당
                uint32_t maxPackedSize = traverseInfo[i].size * 2 + 1024;
                if (packedBuf.size() < maxPackedSize) {
                    packedBuf.resize(maxPackedSize);
                }

                // 2. 데이터 읽기 (vector의 내부 주소 전달)
                const bool res = readData(  Basepath + "/" + traverseInfo[i].path,
                                            reinterpret_cast<char*>(originalBuf.data()),
                                            traverseInfo[i].size);

                if (res == true)
                {
                    int packedLen = PackData(originalBuf.data(), traverseInfo[i].size, packedBuf.data());
                    traverseInfo[i].compressedSize = (uint32_t)packedLen;

                    std::cout << "[" << std::setw(5) << i + 1 << " / " << std::setw(5) << traverseInfo.size() << "] : [ ";
                    std::cout << std::setw(3) << ((packedLen * 100) / traverseInfo[i].size > 100 ? 0 : (packedLen * 100)) / traverseInfo[i].size << " % ] => ";
                    //std::cout << traverseInfo[i].path << " \t offset : " << traverseInfo[i].offset << std::endl;
                    std::cout << traverseInfo[i].path << std::endl;

                    fwrite(packedBuf.data(), packedLen, 1, fp);
                }
                else
                {
                    std::cout << "FAILED" << std::endl;
                    break;
                }
            }
            else
            {
                traverseInfo[i].compressedSize = 0;
                traverseInfo[i].size = 0;
                //std::cout << "[" << i + 1 << " / " << traverseInfo.size() << "] : ";
                std::cout << "[" << std::setw(5) << i + 1 << " / " << std::setw(5) << traverseInfo.size() << "] : ";
                std::cout << traverseInfo[i].path << std::endl;
            }
        }
        
        long entryInfoOffset = ftell(fp);
        writeEntrieInfos(traverseInfo, fp);
        
        std::cout << "Entry info offset : " << entryInfoOffset << std::endl;
        writePakHeader((uint32_t)entryInfoOffset, (uint32_t)traverseInfo.size(), fp);
        
        fclose(fp);
        fp = nullptr;
    }
}


int main(int argc, char** argv)
{
    // 한글 경로 깨짐 방지 (Windows 전용)
    std::locale::global(std::locale(".UTF-8"));

    if (argc < 3)
    {
        std::cout << "-------------------------------------------------------------------------------" << std::endl;
        std::cout << "Arcturus Packer ver 0.3                                2026.01.19" << std::endl;
        std::cout << "-------------------------------------------------------------------------------" << std::endl;
        std::cout << argv[0] << " [PATH that DATA placed] [Output Filename]" << std::endl;
        std::cout << std::endl;
        std::cout << "EX1(Packing)            : " << argv[0] << " -p .\\pack data.pak" << std::endl;
        std::cout << "EX2(pack/unpack verify) : " << argv[0] << " -t .\\pack " << std::endl;
        std::cout << "-------------------------------------------------------------------------------" << std::endl;
        return 0;
    }

    Basepath = std::string(argv[2]);

    std::vector< EntryInfo > traverseInfo;
    system("cls");

    auto start = std::chrono::high_resolution_clock::now();    

    if (!std::string(argv[1]).compare("-p") || !std::string(argv[1]).compare("-P"))
    {
        if (argc < 4)
        {
            std::cout << "Please input save filename." << std::endl;
            return 0;
        }
        std::cout << "Scanning directory: " << fs::absolute(Basepath) << "\n" << std::endl;
        traverseDirectory(Basepath, traverseInfo);
        makePak(traverseInfo, std::string(argv[3]));
    }

    else if (!std::string(argv[1]).compare("-t") || !std::string(argv[1]).compare("-T"))
    {
        std::cout << "Scanning directory: " << fs::absolute(Basepath) << "\n" << std::endl;
        traverseDirectory(Basepath, traverseInfo);
        debugTraverseInfo(traverseInfo);
    }
    
    auto end = std::chrono::high_resolution_clock::now();

    // 전체 걸린 시간 (초 단위 계산)
    std::chrono::duration<double> diff = end - start;
    int totalSeconds = static_cast<int>(diff.count());
    int minutes = totalSeconds / 60;
    int seconds = totalSeconds % 60;

    std::cout << "\n-------------------------------------" << std::endl;
    std::cout << "Packing done !" << std::endl;
    std::cout << "Total elapsed time : " << minutes << "min " << seconds << "sec" << std::endl;
    std::cout << "-------------------------------------" << std::endl;

    return 0;
}