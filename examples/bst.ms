data Tree[T] =
    TreeNil
  | TreeNode { data : T, left : Tree[T], right : Tree[T] };

def insert(tree : Tree[Int], value : Int) : Tree[Int] {
    match tree {
        case TreeNil => return TreeNode(data = value, left = TreeNil(), right = TreeNil());
        case TreeNode { data, left, right } => {
            if (value < data) {
                return TreeNode(data = data, left = insert(left, value), right = right);
            } else {
                return TreeNode(data = data, left = left, right = insert(right, value));
            }
        }
    }
}

def inorder(tree : Tree[Int]) : Unit {
    match tree {
        case TreeNil => return unit;
        case TreeNode { data, left, right } => {
            inorder(left);
            print(data);
            inorder(right);
            return unit;
        }
    }
}

var values : Array[Int] = [3, 2, 6, 4, 5, 1, 9, 8, 7];

var tree : Tree[Int] = TreeNil();

for (i in 0:9) {
    tree = insert(tree, values[i]);
}

inorder(tree);
