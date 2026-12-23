module new_parser.inference;

import new_parser.ast as ast;
import new_parser.type_support as support;

# One inference session belongs to one generic function occurrence (or bound
# matmul method). All partial applications share its substitutions. Bound values
# remain in the original AST so ordinary evaluation and capture rules apply.
export record Deferred {
    definition : Int,
    origin : Int,
    signature : Int,
    params : Array[Int],
    var scope : support.Scope,
    substitutions : support.IntTable,
    states : ast.Arena,
    constraints : ast.Arena,
    owner : Int,
    var done : Bool
}
export def empty() : Deferred {
    return Deferred(-1,-1,0,new Array[Int](0),support.root(),support.table(),ast.arena(),ast.arena(),0,false);
}
