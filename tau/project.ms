module tau.project;

import std.fs as fs;
import std.string as str;
import new_parser.link_support as support;
import tau.support as util;
import tau.config as config;

export record Graph {
    var roots : Array[String],
    states : support.Table,
    packages : support.Table,
    modules : support.Table,
    var directories : Array[String],
    var files : Array[String],
    standard : String
}
implement Graph {
    def visit(var self : Self, project : config.Project, chain : String) : Unit {
        val state = self.states.get(project.root);
        if (state == "active") { util.fail("dependency cycle: " + chain + " -> " + project.name); }
        if (state == "done") { return unit; }
        val identity = project.root + " @ " + project.version;
        val previous = self.packages.get(project.name);
        if (previous != "" and previous != identity) {
            util.fail("package conflict for " + project.name + ": " + previous + " versus " + identity + " (via " + chain + ")");
        }
        self.packages.put(project.name,identity); self.states.put(project.root,"active");
        self.roots = support.add(self.roots,project.source);
        for (i in 0:project.dependency_paths.length()) {
            val dependency = config.load(project.dependency_paths[i]);
            if (dependency.name != project.dependency_names[i]) { util.fail("dependency " + project.dependency_names[i] + " declares package name " + dependency.name); }
            self.visit(dependency,chain + " -> " + project.name);
        }
        self.states.put(project.root,"done");
    }
    def scan(var self : Self, root : String, relative : String) : Unit {
        val path = support.concat(root,relative); val absolute = fs.absolute(path);
        if (not util.inside(root,absolute)) { util.fail("source symlink escapes source root: " + path); }
        if (fs.is_directory(path)) {
            if (support.has(self.directories,absolute)) { util.fail("source directory cycle or alias: " + path); }
            self.directories = support.add(self.directories,absolute);
            val names = util.decode(fs.entries(path));
            for (i in 0:names.length()) {
                if (not str.starts_with(names[i],".") and names[i] != "build") {
                    var child = names[i];
                    if (relative != "") { child = relative + "/" + names[i]; }
                    self.scan(root,child);
                }
            }
        } else {
            if (str.ends_with(relative,".ms")) {
                val module_name = support.join(support.split(str.substring(relative,0,str.length(relative)-3),"/"),".");
                val parts = support.split(module_name,".");
                if (root != self.standard and support.has(["std","ui"],parts[0])) {
                    util.fail("reserved standard-library namespace: " + module_name);
                }
                val previous = self.modules.get(module_name);
                if (previous != "" and previous != absolute) { util.fail("module conflict for " + module_name + ": " + previous + " versus " + absolute); }
                self.modules.put(module_name,absolute); self.files = support.add(self.files,absolute);
            }
        }
    }
}
export def resolve(project : config.Project, standard : String) : Graph {
    val graph = Graph(new Array[String](0),support.table(),support.table(),support.table(),new Array[String](0),new Array[String](0),fs.absolute(standard));
    graph.visit(project,"root");
    if (not fs.is_directory(standard)) { util.fail("standard library not found: " + standard); }
    graph.roots = support.add(graph.roots,fs.absolute(standard));
    for (i in 0:graph.roots.length()) {
        graph.directories = new Array[String](0); graph.scan(graph.roots[i],"");
    }
    return graph;
}
