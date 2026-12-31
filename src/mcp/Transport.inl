    static bool direct(const std::string& name) {
        static const std::set<std::string> names={"debug_get_status","debug_continue","debug_step_into",
            "debug_step_frame","read_memory","write_memory","get_disassembly","set_breakpoint",
            "get_screenshot","controller_button","get_media_info","load_media","search_tools","execute_tool"};
        return names.contains(name);
    }

    void enableRouter() {
        routed=true;
        add("search_tools","Find debugger tools and argument schemas by keyword",
            {{"query",{{"type","string"}}}},[&](const Json& a){
                Json out=Json::array();
                std::string query=a.value("query","");
                for(auto& tool:tools) {
                    auto name=tool.at("name").get<std::string>();
                    auto text=name+" "+tool.at("description").get<std::string>();
                    if(text.find(query)!=std::string::npos) {
                        out.push_back(tool);
                        out.back()["direct"]=direct(name);
                    }
                }
                return out;
            });
        tools.push_back({{"name","execute_tool"},{"description","Call a discovered debugger tool"},
            {"inputSchema",{{"type","object"},{"properties",{{"name",{{"type","string"}}},
                        {"arguments",{{"type","object"}}}}},{"required",{"name"}}}}});
    }

public:
    static int run(const std::string& path,std::ostream& out,int port,bool router) try {
        auto server=create(path);
        if(router) server->enableRouter();
        std::mutex lock;
        auto handle=[&](const std::string& line){
            std::lock_guard guard(lock);
            auto msg=Json::parse(line,nullptr,false);
            Json reply;
            if(msg.is_discarded()) reply={{"jsonrpc","2.0"},{"id",nullptr},
                {"error",{{"code",-32700},{"message","Parse error"}}}};
            else reply=server->request(msg);
            if(server->pending) {
                auto next=std::move(server->pending);
                server=std::move(next);
                if(router) server->enableRouter();
            }
            return reply.is_null()?std::string():reply.dump(-1,' ',false,Json::error_handler_t::replace);
        };
        if(!port) {
            std::string line;
            while(std::getline(std::cin,line)) {
                auto result=handle(line);
                if(!result.empty()) out << result << std::endl;
            }
            return EXIT_SUCCESS;
        }
        if(!ix::initNetSystem()) return EXIT_FAILURE;
        const std::string host="127.0.0.1:"+std::to_string(port);
        ix::HttpServer http(port,"127.0.0.1");
        http.setOnConnectionCallback([&](ix::HttpRequestPtr req,std::shared_ptr<ix::ConnectionState>){
            auto response=[](int code,const std::string& body=""){
                auto r=std::make_shared<ix::HttpResponse>(code,code==200?"OK":code==202?"Accepted":"Rejected");
                r->headers["Content-Type"]="application/json";
                r->body=body;
                return r;
            };
            if(req->headers["Host"]!=host || (req->headers.count("Origin") &&
               req->headers["Origin"]!="http://"+host)) return response(403);
            if(req->uri!="/mcp") return response(404);
            if(req->method!="POST") return response(405);
            if(!req->headers["Content-Type"].starts_with("application/json")) return response(415);
            if(req->body.size()>1048576) return response(413);
            auto result=handle(req->body);
            return response(result.empty()?202:200,result);
        });
        auto listening=http.listen();
        if(!listening.first) throw std::runtime_error(listening.second);
        std::cerr << "MCP listening on http://" << host << "/mcp\n";
        http.start();
        http.wait();
        return EXIT_SUCCESS;
    } catch(const std::exception& e) {
        std::cerr << "MCP: " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
