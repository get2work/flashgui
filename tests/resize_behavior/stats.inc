	bool m_stats_active = false;
	s_frame_stats m_stats;
	void begin_stats() {}
	void begin_record_stats() {}
	void end_record_stats(const std::vector<int>&) {}
	void end_stats(bool) {}
	void end_submit_stats() { unexpected(); }
	void submit(const std::vector<int>&) { unexpected(); }
	void end_frame() { unexpected(); }
