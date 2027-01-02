// MIT License, see LICENSE

// One compiler process holds the parsed prefix. Only its children see the
// body of the edited file, so a failed request cannot poison the next one.
struct EditSession {
    Ftl::EditInput input;
    Ftl::Track::Recorder deps;
    int jobs = 0;
    String file, prefix;
    usize lines = 0;

    void prepare(Vec<Unit>& units) {
        using namespace Ftl;
        auto at = find(units, file, &Unit::shown);
        if (at == units.end() || !at->cxx || count_if(units, [&](const Unit& u) { return u.path == at->path; }) != 1)
            EditInput::restart("the final input must be a unique C++ source");
        input.unit = usize(at - units.begin());
        // Split after the last complete group of includes. Never split an
        // #if, a splice or a block comment. The preprocessor handles the
        // conditions themselves, including in the editable part.
        StringView text(at->src);
        u32 depth = 0, lines_seen = 0;
        usize split = 0;
        while (!text.empty()) {
            usize end = text.find('\n');
            if (end == StringView::npos) break;
            StringView line = text.substr(0, end);
            usize first = line.find_first_not_of(" \t\r");
            if (first != StringView::npos) {
                line.remove_prefix(first);
                if (line.contains("/*") || line.contains('\\')) break;
                if (line.starts_with("#if")) ++depth;
                else if (depth && line.starts_with("#endif")) --depth;
                else if (!(line.starts_with("#include ") || line.starts_with("//")
                           || (depth && (line.starts_with("#else") || line.starts_with("#elif"))))) break;
            }
            text.remove_prefix(end + 1);
            ++lines_seen;
            if (!depth) split = at->src.size() - text.size(), input.prefix_lines = lines_seen;
        }
        prefix = at->src.substr(0, split);
        // Leave room in the line map for inserted lines.
        lines = std::ranges::count(StringView(at->src).substr(split), '\n') + 2048;
        at->src.append(2049, '\n');
    }

    void validate() {
        using namespace Ftl;
        for (const Track::Entry& e : deps.entries) {
            if (e.kind == Track::Read && e.path == file) continue;
            usize at = e.kind == Track::Read ? e.value.find('@') : String::npos;
            if (at != String::npos && Track::stat_sig(e.path.c_str(), false) == StringView(e.value).substr(at + 1))
                continue;
            if (BuildCache::observe(e) != StringView(e.value).substr(0, at)) EditInput::restart(e.path.c_str());
        }
    }

    String request(Options& opt) {
        using namespace Ftl;
        Track::recorder = nullptr;
        if (deps.uncacheable) EditInput::restart(deps.uncacheable);
        if (diag_errors()) diag_finish();
        std::puts("ready");
        std::fflush(nullptr);
        char command[32];
        while (std::fgets(command, sizeof command, stdin)) {
            StringView cmd(command);
            if (cmd == "quit\n") break;
            if (cmd != "check\n" && cmd != "build\n") fatal("--edit expects check, build or quit");
            if (cmd == "build\n" && opt.syntax_only) fatal("--edit -fsyntax-only accepts check or quit");
#if defined(__linux__)
            pid_t pid = fork();
            if (pid < 0) fatal("--edit: cannot fork: {}", std::strerror(errno));
            if (!pid) {
                set_jobs(jobs);
                opt.syntax_only = cmd == "check\n";
                validate();
                String fresh = read_source(file.c_str());
                if (!fresh.starts_with(prefix)) EditInput::restart("include prologue");
                fresh.erase(0, prefix.size());
                if (usize(std::ranges::count(fresh, '\n')) > lines) EditInput::restart("line capacity");
                return fresh;
            }
            int status = 0;
            while (waitpid(pid, &status, 0) < 0)
                if (errno != EINTR) fatal("--edit: waitpid: {}", std::strerror(errno));
            std::printf("result %d\n", WIFEXITED(status) ? WEXITSTATUS(status) : 4);
            std::fflush(stdout);
#endif
        }
        std::exit(0);
    }
};
