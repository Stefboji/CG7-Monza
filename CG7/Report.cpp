// CG7 Monza - Report.cpp: session report: writes your session, runs tools/session_report.py, loads the images
#include "Monza.h"

// write your session (telemetry, laps, result) and run tools/session_report.py in the background
void StartReport()
{
	if (gReportState == 1) return;
	_mkdir("data");
	_mkdir("data\\session");
	{
		std::ofstream f("data/session/telemetry.csv");
		f << "lap,dist,time,speed,throttle,brake,gear,cond\n";
		for (auto& t : gTel)
			f << t.lap << "," << t.dist << "," << t.time << "," << t.speed << "," << t.throttle << "," << (t.brake ? 1 : 0) << "," << t.gear << "," << t.cond << "\n";
	}
	{
		std::ofstream f("data/session/laps.csv");
		f << "lap,time,compound,cond,pitted,flat\n";
		for (auto& l : gLapRecords)
			f << l.lap << "," << l.time << "," << kCompoundName[l.compound] << "," << l.cond << "," << (l.pitted ? 1 : 0) << "," << (l.flat ? 1 : 0) << "\n";
	}
	{
		std::ofstream f("data/session/summary.txt");
		char hex[16];
		snprintf(hex, sizeof(hex), "%02X%02X%02X", (int)(gPlayerLivery.r * 255), (int)(gPlayerLivery.g * 255), (int)(gPlayerLivery.b * 255));
		f << "MODE " << (gMode == MODE_RACE ? "R" : "Q") << "\nYEAR " << gTrack.year << "\nTRACKLEN " << gTrack.length
		  << "\nREF " << gDrivers[gRef].code << "\nLIVERY " << hex << "\nPITSTOPS " << gPitStops << "\nPUNCTURES " << gPunctures
		  << "\nSTARTTYRE " << kCompoundName[gStartCompound] << "\nGHOSTS";
		for (size_t k = 0; k < gDrivers.size(); k++)
			if (gDrivers[k].active && (int)k != gRef) f << " " << gDrivers[k].code;
		f << "\n";
		if (gMode == MODE_RACE)
		{
			f << "RACELAPS " << gRaceLaps << "\nGRIDSLOT " << (gRaceSlot >= 0 ? gRaceCars[gRaceSlot].code : "BACK") << "\n";
			for (size_t i = 0; i < gResults.size(); i++)
				f << "RESULT " << i + 1 << " " << gResults[i].code << " " << gResults[i].laps << " " << gResults[i].time << " "
				  << (gResults[i].dnf ? 1 : 0) << " " << (gResults[i].you ? 1 : 0) << "\n";
		}
	}
	// python: data/python.txt (e.g. the FastF1 venv), else "python" on the PATH
	std::string py = "python";
	{
		std::ifstream f("data/python.txt");
		std::string line;
		if (std::getline(f, line) && !line.empty()) py = line;
	}
	_mkdir("output");
	gReportDir = "OUTPUT/LATEST (AND OUTPUT/SESSION_<DATE>)";
	std::string cmd = "\"\"" + py + "\" tools\\session_report.py > output\\report_log.txt 2>&1\"";
	for (auto t : gReportTex) glDeleteTextures(1, &t);
	gReportTex.clear(); gReportSize.clear(); gReportTitle.clear();
	gReportView = -1;
	gReportState = 1;
	printf("Session report: %s\n", cmd.c_str());
	std::thread([cmd]() { gReportState = std::system(cmd.c_str()) == 0 ? 2 : 3; }).detach();
}

void LoadReportImages()
{
	std::ifstream list("output/latest/images.txt");
	std::string line;
	while (std::getline(list, line))
	{
		size_t bar = line.find('|');
		std::string file = line.substr(0, bar), title = bar == std::string::npos ? file : line.substr(bar + 1);
		int w, h, ch;
		stbi_set_flip_vertically_on_load(true);
		unsigned char* d = stbi_load(("output/latest/" + file).c_str(), &w, &h, &ch, 4);
		if (!d) continue;
		GLuint t;
		glGenTextures(1, &t);
		glBindTexture(GL_TEXTURE_2D, t);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, d);
		glGenerateMipmap(GL_TEXTURE_2D);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		stbi_image_free(d);
		gReportTex.push_back(t);
		gReportSize.push_back(glm::ivec2(w, h));
		gReportTitle.push_back(title);
	}
	gReportView = gReportTex.empty() ? -1 : 0;
	if (gReportTex.empty()) gReportState = 3;
	printf("Session report: %zu images\n", gReportTex.size());
}
