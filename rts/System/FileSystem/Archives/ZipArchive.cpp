/* This file is part of the Spring engine (GPL v2 or later), see LICENSE.html */

#include "ZipArchive.h"

#include <algorithm>
#include <stdexcept>
#include <cassert>

#include "System/StringUtil.h"
#include "System/Log/ILog.h"
#include "System/Threading/ThreadPool.h"
#include "System/TimeUtil.h"

#ifdef RAPID_LIBDEFLATE
#include <limits>
#include <memory>
#include <new>
#include <libdeflate.h>

// Inflates a deflate entry in one call when its packed bytes fit the scratch
// buffer, and checks size and CRC against the zip directory. Stored, empty,
// encrypted and large entries, and every failure, are left to MiniZip's reader.
static bool TryInflateEntry(unzFile zip, const unz_file_info& fi, std::vector<std::uint8_t>& buffer)
{
	constexpr size_t maxInput = 8 * 1024 * 1024;

	if (fi.compression_method != Z_DEFLATED || (fi.flag & 1) != 0)
		return false;
	if (fi.uncompressed_size == 0 || fi.compressed_size == 0 || fi.compressed_size > maxInput)
		return false;
	// MiniZip's reader cannot return 2 GiB or more; keep that result
	if (fi.uncompressed_size > static_cast<uLong>(std::numeric_limits<int>::max()))
		return false;

	using Decoder = std::unique_ptr<libdeflate_decompressor, decltype(&libdeflate_free_decompressor)>;
	thread_local Decoder decoder(libdeflate_alloc_decompressor(), libdeflate_free_decompressor);
	if (!decoder)
		return false;

	const size_t packedSize = fi.compressed_size;
	thread_local std::unique_ptr<std::uint8_t[]> input;
	thread_local size_t capacity = 0;
	if (capacity < packedSize) {
		const size_t next = std::min(maxInput, std::max(packedSize, capacity * 2));
		auto mem = std::unique_ptr<std::uint8_t[]>(new (std::nothrow) std::uint8_t[next]);
		if (!mem)
			return false;
		input = std::move(mem);
		capacity = next;
	}

	int method = 0;
	int level = 0;
	// raw: MiniZip hands out the packed bytes and skips its own inflate and CRC check
	if (unzOpenCurrentFile2(zip, &method, &level, 1) != UNZ_OK)
		return false;

	const int bytesRead = unzReadCurrentFile(zip, input.get(), static_cast<unsigned>(packedSize));
	const bool closed = (unzCloseCurrentFile(zip) == UNZ_OK);
	if (!closed || method != Z_DEFLATED || bytesRead < 0 || static_cast<size_t>(bytesRead) != packedSize)
		return false;

	buffer.resize(fi.uncompressed_size);

	size_t consumed = 0;
	const auto result = libdeflate_deflate_decompress_ex(
		decoder.get(), input.get(), packedSize, buffer.data(), buffer.size(), &consumed, nullptr);
	if (result != LIBDEFLATE_SUCCESS || consumed != packedSize)
		return false;

	return libdeflate_crc32(0, buffer.data(), buffer.size()) == fi.crc;
}
#endif

IArchive* CZipArchiveFactory::DoCreateArchive(const std::string& filePath) const
{
	return new CZipArchive(filePath);
}

CZipArchive::CZipArchive(const std::string& archiveName)
	: CBufferedArchive(archiveName)
{
	static_assert(ThreadPool::MAX_THREADS <= CZipArchive::MAX_THREADS, "MAX_THREADS mismatch");
	static_assert(sizeof(decltype(afi)::ValueType) * 8 >= ThreadPool::MAX_THREADS);

	std::scoped_lock lck(archiveLock); //not needed?

	unzFile zip = nullptr;

	if ((zip = unzOpen(archiveName.c_str())) == nullptr) {
		LOG_L(L_ERROR, "[%s] error opening \"%s\"", __func__, archiveName.c_str());
		return;
	}

	unz_global_info64 globalZipInfo;

	memset(&globalZipInfo, 0, sizeof(globalZipInfo));
	unzGetGlobalInfo64(zip, &globalZipInfo);

	// We need to map file positions to speed up opening later
	fileEntries.reserve(globalZipInfo.number_entry);

	for (int ret = unzGoToFirstFile(zip); ret == UNZ_OK; ret = unzGoToNextFile(zip)) {
		unz_file_info info;
		char fName[512];

		if (unzGetCurrentFileInfo(zip, &info, fName, sizeof(fName), nullptr, 0, nullptr, 0) != UNZ_OK)
			continue;

		if (fName[0] == 0)
			continue;

		const size_t fNameLen = strlen(fName);

		// exclude directory names
		if ((fName[fNameLen - 1] == '/') || (fName[fNameLen - 1] == '\\'))
			continue;

		unz_file_pos fp{};
		unzGetFilePos(zip, &fp);

		const auto& fd = fileEntries.emplace_back(FileEntry{
			std::move(fp), //fp
			static_cast<int>(info.uncompressed_size), //size
			fName, //origName
			static_cast<uint32_t>(info.crc), //crc
			static_cast<uint32_t>(CTimeUtil::DosTimeToTime64(info.dosDate)) //modTime
		});

		lcNameIndex.emplace(StringToLower(fd.origName), fileEntries.size() - 1);
	}

	zipPerThread[0] = zip;

	parallelAccessNum = ThreadPool::GetNumThreads(); // will open NumThreads parallel archives, this way GetFile() is no longer needs to be mutex locked
	sem = std::make_unique<decltype(sem)::element_type>(parallelAccessNum);
	const auto maxBitMask = (1u << parallelAccessNum) - 1;
	afi.SetMaxBitsMask(maxBitMask);
}

CZipArchive::~CZipArchive()
{
	std::scoped_lock lck(archiveLock); //not needed?

	for (auto& zip : zipPerThread) {
		if (zip) {
			unzClose(zip);
			zip = nullptr;
		}
	}
}


const std::string& CZipArchive::FileName(uint32_t fid) const
{
	assert(IsFileId(fid));
	return fileEntries[fid].origName;
}

int32_t CZipArchive::FileSize(uint32_t fid) const
{
	assert(IsFileId(fid));
	return fileEntries[fid].size;
}

IArchive::SFileInfo CZipArchive::FileInfo(uint32_t fid) const
{
	assert(IsFileId(fid));
	const auto& fe = fileEntries[fid];
	return IArchive::SFileInfo {
		.fileName = fe.origName,
		.specialFileName = "",
		.size = fe.size,
		.modTime = fe.modTime
	};
}

// To simplify things, files are always read completely into memory from
// the zip-file, since zlib does not provide any way of reading more
// than one file at a time
int CZipArchive::GetFileImpl(uint32_t fid, std::vector<std::uint8_t>& buffer)
{
	// this below will lead to expensive on-demand creation of thisThreadZip
	// in case actual number of parallel threads entering this function is
	// less than ThreadPool::GetThreadNum(). E.g. when counting_semaphore
	// dictates for less than ThreadPool::GetThreadNum() simultaneous IO operations
	//unzFile& thisThreadZip = zipPerThread[ThreadPool::GetThreadNum()];

	const auto tnum = afi.AcquireScoped();
	assert(tnum < parallelAccessNum);
	unzFile& thisThreadZip = zipPerThread[tnum];

	if (!thisThreadZip) {
		thisThreadZip = unzOpen(GetArchiveFile().c_str());
	}

	// Prevent opening files on missing/invalid archives
	if (thisThreadZip == nullptr)
		return -4;

	assert(IsFileId(fid));

	unzGoToFilePos(thisThreadZip, &fileEntries[fid].fp);

	unz_file_info fi;
	unzGetCurrentFileInfo(thisThreadZip, &fi, nullptr, 0, nullptr, 0, nullptr, 0);

#ifdef RAPID_LIBDEFLATE
	buffer.clear();
	if (TryInflateEntry(thisThreadZip, fi, buffer))
		return 1;
#endif

	if (unzOpenCurrentFile(thisThreadZip) != UNZ_OK)
		return -3;

	buffer.clear();
	buffer.resize(fi.uncompressed_size);

	int ret = 1;

	if (!buffer.empty() && unzReadCurrentFile(thisThreadZip, buffer.data(), buffer.size()) != buffer.size())
		ret -= 2;
	if (unzCloseCurrentFile(thisThreadZip) == UNZ_CRCERROR)
		ret -= 1;

	if (ret != 1)
		buffer.clear();

	return ret;
}

