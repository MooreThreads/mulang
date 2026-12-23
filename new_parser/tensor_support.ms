module new_parser.tensor_support;
import new_parser.ast as ast;

export def scalar(name : String) : Int {
    if (name == "__mod_std__tensor__F32") { return 2; }
    if (name == "__mod_std__tensor__F64") { return 3; }
    if (name == "__mod_std__tensor__I64") { return 1; }
    if (name == "__mod_std__tensor__BOOL") { return 4; }
    return 0;
}
export def intrinsic(name : String) : Int {
    if (name == "__mod_std__tensor__empty") { return 9; }
    if (name == "__mod_std__tensor__zeros") { return 0; }
    if (name == "__mod_std__tensor__ones") { return 1; }
    if (name == "__mod_std__tensor__full") { return 2; }
    if (name == "__mod_std__tensor__from_array") { return 3; }
    if (name == "__mod_std__tensor__reshape") { return 4; }
    if (name == "__mod_std__tensor__assert_shape") { return 5; }
    if (name == "__mod_std__tensor__rand") { return 6; }
    if (name == "__mod_std__tensor__randn") { return 7; }
    if (name == "__mod_std__tensor__xavier_uniform") { return 8; }
    return -1;
}

export def template(nodes : Array[ast.Node], index : Int) : Bool {
    val node = nodes[index];
    if (node.tag == "ExternBody") { return true; }
    if ((node.text == "Tensor" and (node.tag == "TNamedType" or node.tag == "TAppliedType")) or (intrinsic(node.text) >= 0 and (node.tag == "EVar" or node.tag == "SGenericDef"))) { return true; }
    for (i in 0:node.children.length()) { if (template(nodes, node.children[i])) { return true; } }
    return false;
}

# Linked arenas can share syntax subtrees. A whole-program feature scan must
# visit arena slots once rather than recursively revisiting that DAG.
export def program(nodes : Array[ast.Node]) : Bool {
    for (i in 0:nodes.length()) {
        val node = nodes[i];
        if (node.tag == "ExternBody") { return true; }
        if ((node.text == "Tensor" and (node.tag == "TNamedType" or node.tag == "TAppliedType")) or (intrinsic(node.text) >= 0 and (node.tag == "EVar" or node.tag == "SGenericDef"))) { return true; }
    }
    return false;
}

# Runtime scope/graph intrinsics retain their ordinary declared signatures.
export def autodiff(name : String) : Int {
    if (name == "__mod_std__autodiff__record") { return 0; }
    if (name == "__mod_std__autodiff__watch") { return 1; }
    if (name == "__mod_std__autodiff__backward") { return 2; }
    if (name == "__mod_std__autodiff__backward_with") { return 3; }
    if (name == "__mod_std__autodiff__grad") { return 4; }
    if (name == "__mod_std__autodiff__has_grad") { return 5; }
    if (name == "__mod_std__autodiff__close") { return 6; }
    if (name == "__mod_std__autodiff__stop_gradient") { return 7; }
    return -1;
}
