	bool m_stats_active = false;
	s_frame_stats m_stats;
	void begin_stats() {}
	void begin_record_stats() {}
	struct s_producer { void clear() { unexpected(); } };
	void end_record_stats(const std::vector<int>&) {}
	void end_record_stats(const std::vector<int>&, const s_producer&) noexcept { if (m_stats_active) unexpected(); }
	void submit_target(uint16_t, const s_producer&, const std::vector<int>&) { unexpected(); }
	void end_stats(bool) {}
	void end_submit_stats() { unexpected(); }
	void submit(const std::vector<int>&) { unexpected(); }
	void end_frame() { unexpected(); }
