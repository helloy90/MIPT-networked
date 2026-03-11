#pragma once

#include <cstdint>
#include <fstream>
#include <iostream>
#include <optional>


enum class LogType : uint8_t
{
	None,
	Info,
	Warning,
	Error,
};

class Logger
{
public:
	struct InitInfo
	{
		bool useCout = false;
		bool useOstream = false;
	};

public:
	Logger(const Logger&) = delete;
	Logger& operator=(const Logger&) = delete;
	Logger(Logger&&) = delete;
	Logger& operator=(Logger&&) = delete;

	void init(const InitInfo& info)
	{
		if (inited)
		{
			return;
		}
		useCout = info.useCout;
		if (info.useOstream)
		{
			stream.emplace("latest.log");
		}

		inited = true;
	}

	static Logger& get()
	{
		static Logger logger;
		return logger;
	}

	template <class... Args>
	void log(LogType type, const Args&... args)
	{
		if (!inited) [[unlikely]]
		{
			return;
		}
		if (stream)
		{
			stream.value() << msg.at(type);
			(stream.value() << ... << args);
			stream.value() << std::endl;
		}
		if (useCout)
		{
			std::cout << msg.at(type);
			(std::cout << ... << args);
			std::cout << std::endl;
		}
	}

private:
	Logger() {}

private:
	bool useCout = false;
	std::optional<std::ofstream> stream;
	bool inited = false;

	static inline const std::unordered_map<LogType, const std::string> msg = {
		{LogType::None, ""},
		{LogType::Info, "<<INFO>> "},
		{LogType::Warning, "<<WARNING>> "},
		{LogType::Error, "<<ERROR>> "},
	};
};