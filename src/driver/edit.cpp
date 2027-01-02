// MIT License, see LICENSE

// One compiler process holds the parsed prefix. Only its children see the
// body of the edited file, so a failed request cannot poison the next one.
struct EditSession {
    Ftl::EditInput input;
    Ftl::Track::Recorder deps;
    int jobs = 0;
    String file, prefix;
    usize lines = 0;
    Live::Build live;
    Ftl::Backend::FuncCodeCache funcs;
    String pack;
    int pack_fd = -1;
    int channel = -1;

    void finish() {
        using namespace Ftl;
        if (live.link.session && pack_fd >= 0) live.save(pack_fd);
        if (funcs.fresh.empty()) return;
        if (pack_fd >= 0) write_all(pack_fd, BuildCache::encode_pack(funcs.fresh));
        if (funcs.verify)
            std::fprintf(stderr, "function code cache: %zu reused (verified), %zu generated\n",
                         funcs.hits.load(), funcs.misses.load());
    }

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

    void watch(const Options& opt, const IncludePlan& plan, const Vec<Unit>& units, const Ftl::LexResult& lx) {
        using namespace Ftl;
        const String& root = opt.live_path;
        const String prefix = root == "/" ? root : root + '/';
        StringSet c_files;
        UnorderedMap<String, String> names;
        auto record = [&](const String& name, const String& path, bool cxx) {
            if (!cxx) c_files.insert(path);
            else if (opt.live_project ? path.starts_with(prefix) : path == root) names[name] = path;
        };
        for (const Unit& u : units) {
            if (!opt.live_project && u.path == root) EditInput::restart("select an included header, not a source input");
            record(u.shown, u.path, u.cxx);
        }
        for (u32 f : plan.pushed)
            record(plan.paths[f], canonical_path(plan.paths[f]), plan.search_cxx[plan.search_of[f]]);
        if (deps.uncacheable) EditInput::restart(deps.uncacheable);
        Track::recorder = nullptr;
        // Sort physical reads: the preprocessor can visit headers in parallel.
        // Only the selected C++ inputs may change. Keep everything else,
        // including headers shared with C, in the immutable host signature.
        Vec<Pair<String, String>> reads;
        for (const auto& e : deps.entries)
            if (e.kind == Track::Read) reads.emplace_back(e.path, e.value);
        sort(reads);
        String manifest;
        for (const auto& [name, value] : reads) {
            usize at = value.find('@');
            StringView hash = StringView(value).substr(0, at);
            live.inputs.field(name);
            auto it = names.find(name);
            if (it == names.end() || c_files.contains(it->second)) {
                live.inputs.field(hash);
                continue;
            }
            const String& path = it->second;
            live.inputs.field(path);
            if (!live.watched.contains(path)) manifest += path + '\0';
            // Do not replace the preprocessor's observation with this read:
            // the file may have changed (or just aged past the stat cutoff).
            String text = read_source(path.c_str());
            if (hash128(text).hex() != hash) EditInput::restart("live input changed while it was read");
            // A pragma or line splice can change a layout without leaving
            // an expanded token at the site. Treat such files as read-only.
            bool safe = !text.contains("_Pragma") && !text.contains("__pragma") && !text.contains("__attribute__")
                        && !text.contains("\\\n") && !text.contains("\\\r\n") && !text.contains("%:");
            for (StringView rest(text); !rest.empty();) {
                usize n = rest.find('\n');
                StringView line = rest.substr(0, n);
                if (line.contains('#')) {
                    if (line.contains("pragma") && !line.starts_with("#pragma once")) safe = false;
                    live.inputs.field(line);
                }
                if (n == StringView::npos) break;
                rest.remove_prefix(n + 1);
            }
            if (!safe) {
                if (!opt.live_project) EditInput::restart("pragma, attribute or splice in live header");
                live.inputs.field(hash);
                continue;
            }
            if (!live.watched.contains(path)) {
                live.watched[path] = live.files.size();
                live.files.push_back({path, std::move(text), at == String::npos ? String{} : value.substr(at + 1)});
            }
            live.watched[name] = live.watched.at(path);
        }
        if (live.files.empty()) EditInput::restart("no editable C++ inputs in the selection");
        if (opt.live_project && !live.link.revision)
            write_output_file((opt.output + ".inputs").c_str(), {manifest}, false);
        // A macro argument can be duplicated, pasted or stringified, even
        // when it looks like a standalone declaration on the next line.
        if (channel >= 0) {
            for (const Unit& u : units)
                if (live.watched.contains(u.path)) live.files[live.watched.at(u.path)].main = true;
            for (SrcLoc at : lx.macro_at) {
                const char* name;
                u32 line;
                if (diag_line_file(at.line, &name, &line) && live.watched.contains(name))
                    live.files[live.watched.at(name)].macros.insert(line);
            }
            for (auto [a, b] : lx.multiline_macros) {
                const char* name;
                u32 line;
                if (diag_line_file(a, &name, &line) && live.watched.contains(name))
                    live.files[live.watched.at(name)].main = false;
            }
            live.source.capture_folds = true;
        }
    }

    void validate() {
        using namespace Ftl;
        for (const Track::Entry& e : deps.entries) {
            if (e.kind == Track::Read && e.path == file) continue;
            if ((e.kind == Track::Read || e.kind == Track::Probe) && live.watched.contains(e.path)) continue;
            usize at = e.kind == Track::Read ? e.value.find('@') : String::npos;
            if (at != String::npos && Track::stat_sig(e.path.c_str(), false) == StringView(e.value).substr(at + 1))
                continue;
            if (BuildCache::observe(e) != StringView(e.value).substr(0, at)) EditInput::restart(e.path.c_str());
        }
    }

    static int wait_worker(pid_t pid) {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0)
            if (errno != EINTR) Ftl::fatal("--edit: waitpid: {}", std::strerror(errno));
        return WIFEXITED(status) ? WEXITSTATUS(status) : 4;
    }

    static int receive(int fd) {
        unsigned char c;
        ssize_t n;
        do n = read(fd, &c, 1); while (n < 0 && errno == EINTR);
        return n == 1 ? int(c) : -1;
    }

    // Keep the initial typed program for undo and at most one newer
    // program. Otherwise inserting a statement would force every later
    // numeric edit through the entire frontend until that statement went away.
    static constexpr int reparse = 75;
    bool retain(Options& opt, Ftl::Program& prog, Ftl::IR::LowerOptions& lo) {
#if defined(__linux__) || defined(__APPLE__)
        using namespace Ftl;
        if (channel < 0) return false;
        live.retain_leaves(prog);
        if (none_of(live.files, [](const auto& input) { return !input.leaves.empty(); })) {
            close(channel);
            set_jobs(jobs);
            return false;
        }
        for (usize k = 0; k < prog.globals.size(); ++k) prog.globals[k]->id = i32(k);
        for (bool first = true;; first = false) {
            pid_t pid = Run::fork_child();
            if (!pid) {
                close(channel);
                set_jobs(jobs);
                if (first) return false; // Already checked by the full frontend.
                validate();
                // Fragment parsers must not inherit the whole program's
                // language boundaries, unit visibility or observation sink.
                auto saved = exchange(parse_setup, ParseSetup{});
                if (!live.replay(prog, lo)) _exit(reparse);
                parse_setup = saved;
                return true;
            }
            int status = wait_worker(pid);
            if (first && status) std::exit(status);
            if (!live.link.revision) {
                live.restore(Run::read_whole_fd(pack_fd));
                close(pack_fd);
                pack_fd = -1;
                opt.output += ".update";
            }
            char reply = char(status);
            if (write_all(channel, StringView(&reply, 1))) _exit(0);
            // A checkpoint can skip requests. The owner assigns the
            // revision, even after a rejected edit or a partial undo.
            auto* bytes = reinterpret_cast<unsigned char*>(&live.link.revision);
            for (usize i = 0; i < sizeof(live.link.revision); ++i) {
                int c = receive(channel);
                if (c < 0) _exit(0);
                bytes[i] = static_cast<unsigned char>(c);
            }
        }
#else
        return false;
#endif
    }

    String request(Options& opt) {
        using namespace Ftl;
        Track::recorder = nullptr;
        if (deps.uncacheable) EditInput::restart(deps.uncacheable);
        if (diag_errors()) diag_finish();
        const char* verify = std::getenv("FTLC_CACHE_VERIFY");
        funcs.verify = verify && *verify && std::strcmp(verify, "0") != 0;
        if (opt.live) live.link.session = Hasher().field(opt.output).add_u64(Clock::now().time_since_epoch().count()).finish().lo | 1;
        std::puts("ready");
        std::fflush(nullptr);
        char command[32];
        struct Checkpoint {
            int fd = -1;
            pid_t pid = -1;
            void stop() {
                if (fd >= 0) close(fd), wait_worker(pid);
            }
        } typed[2];
        while (std::fgets(command, sizeof command, stdin)) {
            StringView cmd(command);
            if (cmd == "quit\n") break;
            bool update = opt.live && cmd == "update\n";
            if (update && live.index.empty()) fatal("--live needs a successful build before update");
            if (opt.live && !live.index.empty() && cmd == "build\n") fatal("--live: restart to rebuild the host");
            if (!update && cmd != "check\n" && cmd != "build\n") fatal("--edit expects check, build or quit");
            if (cmd == "build\n" && opt.syntax_only) fatal("--edit -fsyntax-only accepts check or quit");
#if defined(__linux__) || defined(__APPLE__)
            // The first successful build sends a private code pack back to
            // this checkpoint. Later children inherit it read-only. A short
            // write, a crash, or a failed compile cannot publish a partial pack.
            if (cmd == "build\n" && pack.empty()) pack_fd = Run::temp_fd(temp_root());
            if (opt.live && cmd == "build\n" && pack_fd < 0) fatal("--live: cannot create host index");
            if (update) {
                ++live.link.revision;
                StringView revision(reinterpret_cast<const char*>(&live.link.revision), sizeof(live.link.revision));
                int status = reparse;
                for (auto& t : typed) {
                    if (t.fd < 0) continue;
                    if (write_all(t.fd, revision) || (status = receive(t.fd)) < 0) fatal("--live: lost typed checkpoint");
                    if (status != reparse) break;
                }
                if (status != reparse) {
                    std::printf("result %d\n", status);
                    std::fflush(stdout);
                    continue;
                }
            }
            int pair[2];
            bool offer = !opt.live_path.empty() && (pack_fd >= 0 || update) && !socketpair(AF_UNIX, SOCK_STREAM, 0, pair);
            pid_t pid = Run::fork_child();
            if (!pid) {
                for (auto& t : typed) if (t.fd >= 0) close(t.fd);
                if (offer) close(pair[0]), channel = pair[1];
                else set_jobs(jobs);
                opt.syntax_only = cmd == "check\n";
                if (update) opt.output += ".update";
                if (!opt.live && !opt.syntax_only && (pack_fd >= 0 || !pack.empty())) Backend::func_code_cache = &funcs;
                validate();
                if (!opt.live_path.empty()) return {};
                String fresh = read_source(file.c_str());
                if (!fresh.starts_with(prefix)) EditInput::restart("include prologue");
                fresh.erase(0, prefix.size());
                if (usize(std::ranges::count(fresh, '\n')) > lines) EditInput::restart("line capacity");
                return fresh;
            }
            Checkpoint& retained = typed[update];
            if (offer) {
                close(pair[1]);
                if (receive(pair[0]) == 0) {
                    retained.stop();
                    retained = {pair[0], pid};
                }
                else close(pair[0]);
            }
            int status = retained.pid == pid ? 0 : wait_worker(pid);
            if (pack_fd >= 0) {
                if (status == 0) {
                    pack = Run::read_whole_fd(pack_fd);
                    if (opt.live) live.restore(pack), pack.clear();
                    else if (!BuildCache::decode_pack(pack, funcs.old)) funcs.old.clear(), pack.clear();
                }
                close(pack_fd);
                pack_fd = -1;
            }
            std::printf("result %d\n", status);
            std::fflush(stdout);
#endif
        }
        for (auto& t : typed) t.stop();
        std::exit(0);
    }
};
