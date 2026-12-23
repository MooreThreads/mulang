module digits.app;

import std.fs as fs;
import std.io as io;
import std.random as random;
import std.tensor as tensor;
import std.string as str;
import digits.data as data;
import digits.model as model;
import digits.util as util;

record Options {
    var directory : String,
    var model_path : String,
    var train_limit : Int,
    var test_limit : Int,
    var epochs : Int,
    var rate : Double,
    var seed : Int,
    var batch_size : Int,
    var index : Int
}

def usage() : Unit {
    io.write_all("MNIST handwritten digit recognition in Mulang\n\n");
    io.write_all("Usage: mnist COMMAND --data DIRECTORY [OPTIONS]\n\n");
    io.write_all("Commands:\n  train       Train on mnist_train.csv, evaluate on mnist_test.csv, save model\n  evaluate    Load a model and evaluate on mnist_test.csv\n  predict     Show and classify one image from mnist_test.csv\n\n");
    io.write_all("Options:\n  --data PATH          CSV directory (required)\n  --model PATH         Model path (default: build/model.pt)\n  --train-limit N      Training rows (default: 10000)\n  --test-limit N       Evaluation rows (default: 1000)\n  --epochs N           Training epochs (default: 10)\n  --rate DECIMAL       SGD learning rate, 0 < rate <= 1 (default: 0.1)\n  --seed N             Initialization/shuffle seed, 1..2147483646 (default: 42)\n  --batch-size N       Mini-batch size, 1..1024 (default: 64)\n  --index N            Prediction row, starting at zero (default: 0)\n  --help               Show this help\n");
}

def positive(text : String, maximum : Int) : Int {
    val value = util.natural(text, maximum);
    if (value == 0) { util.fail("expected a positive integer: " + text); }
    return value;
}

def learning_rate(text : String) : Double {
    if (text == "") { util.fail("empty learning rate"); }
    var value = 0.0; var divisor = 1.0; var fractional = false; var digits = 0;
    for (i in 0:str.length(text)) {
        val c = str.byte_at(text, i);
        if (c == 46 and not fractional) { fractional = true; }
        else {
            if (c < 48 or c > 57) { util.fail("learning rate must be a decimal in (0, 1]"); }
            value = value * 10.0 + cvtDouble(c-48); digits += 1;
            if (fractional) { divisor = divisor * 10.0; }
            if (digits > 12) { util.fail("learning rate has too many digits"); }
        }
    }
    value = value / divisor;
    if (digits == 0 or value <= 0.0 or value > 1.0) { util.fail("learning rate must be in (0, 1]"); }
    return value;
}

def options(command : String, args : Array[String]) : Options {
    val result = Options("", "build/model.pt", 10000, 1000, 10, 0.1, 42, 64, 0);
    val seen = new Array[String](args.length(), ""); var count = 0; var i = 1;
    while (i < args.length()) {
        val name = args[i];
        for (j in 0:count) { if (seen[j] == name) { util.fail("duplicate option: " + name); } }
        seen[count] = name; count += 1;
        if (i+1 >= args.length()) { util.fail("missing value for " + name); }
        val value = args[i+1]; i += 2;
        if (name == "--data") { result.directory = value; }
        else { if (name == "--model") { result.model_path = value; }
        else { if (name == "--test-limit" and command != "predict") { result.test_limit = positive(value, 1000000); }
        else { if (name == "--index" and command == "predict") { result.index = util.natural(value, 1000000); }
        else { if (name == "--train-limit" and command == "train") { result.train_limit = positive(value, 1000000); }
        else { if (name == "--epochs" and command == "train") { result.epochs = positive(value, 10000); }
        else { if (name == "--seed" and command == "train") { result.seed = positive(value, 2147483646); }
        else { if (name == "--rate" and command == "train") { result.rate = learning_rate(value); }
        else { if (name == "--batch-size" and command == "train") { result.batch_size = positive(value, 1024); }
        else { util.fail("unknown option for " + command + ": " + name); } } } } } } } } }
    }
    if (result.directory == "") { util.fail("--data DIRECTORY is required"); }
    if (result.model_path == "") { util.fail("--model path must not be empty"); }
    return result;
}

def metrics(label : String, value : model.Metrics) : Unit {
    val percent = 100.0*cvtDouble(value.correct)/cvtDouble(value.count);
    io.write_all("%s: loss=%s accuracy=%s%% (%d/%d)\n" % (label, value.loss, percent, value.correct, value.count));
}

def prepare_parent(path : String) : Unit {
    var slash = -1;
    for (i in 0:str.length(path)) { if (str.byte_at(path, i) == 47) { slash = i; } }
    if (slash > 0) { fs.create_directories(str.substring(path, 0, slash)); }
}

export def run(args : Array[String]) : Unit {
    if (args.length() == 0) { usage(); return unit; }
    for (i in 0:args.length()) { if (args[i] == "--help" or args[i] == "-h") { usage(); return unit; } }
    val command = args[0];
    if (command != "train" and command != "evaluate" and command != "predict") { util.fail("unknown command: " + command); }
    val config = options(command, args);
    val test_path = config.directory + "/mnist_test.csv";
    if (command == "train") {
        io.write_all("Loading CSV and normalizing all 784 pixels (no pooling)...\n");
        val training = data.load(config.directory + "/mnist_train.csv", config.train_limit);
        val testing = data.load(test_path, config.test_limit);
        io.write_all("Loaded %d training and %d test images; network 784 -> 256 -> Sigmoid -> 10 -> Softmax; batch=%d seed=%d\n" % (training.count, testing.count, config.batch_size, config.seed));
        val classifier = model.create(config.seed); val shuffle = random.generator(config.seed);
        val state = model.optimizer();
        metrics("before training / test", model.evaluate(classifier, testing));
        for (epoch in 0:config.epochs) {
            val trained = model.train_epoch(classifier, state, training, config.rate, shuffle, config.batch_size);
            metrics("epoch %d / online train" % (epoch+1,), trained);
            metrics("epoch %d / test" % (epoch+1,), model.evaluate(classifier, testing));
        }
        prepare_parent(config.model_path);
        tensor.save(model.state_dict(classifier), config.model_path);
        io.write_all("Saved model: " + config.model_path + "\n");
        return unit;
    }
    val classifier = model.load(config.model_path);
    if (command == "evaluate") {
        metrics("test", model.evaluate(classifier, data.load(test_path, config.test_limit)));
        return unit;
    }
    val image = data.image(test_path, config.index);
    val prediction = model.predict(classifier, data.normalize(image.pixels), image.label);
    io.write_all(data.render(image.pixels));
    io.write_all("row=%d label=%d prediction=%d confidence=%s\n" % (config.index, image.label, prediction.digit, prediction.probabilities[prediction.digit]));
    io.write_all("probabilities [0..9]: %s\n" % (prediction.probabilities,));
}
