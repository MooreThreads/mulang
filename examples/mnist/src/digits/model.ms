module digits.model;

import std.random as random;
import std.autodiff as ad;
import std.tensor.init as init;
import std.tensor as tensor;
import digits.data as data;
import digits.util as util;
from std.tensor import F64, zeros, from_array, linear, sigmoid, argmax;

export record Classifier {
    input_weights : Tensor[F64, 784, 256],
    hidden_bias : Tensor[F64, 256],
    output_weights : Tensor[F64, 256, 10],
    output_bias : Tensor[F64, 10]
}
export record Optimizer {
    input_velocity : Tensor[F64, 784, 256],
    hidden_velocity : Tensor[F64, 256],
    output_velocity : Tensor[F64, 256, 10],
    bias_velocity : Tensor[F64, 10]
}
export record Prediction { digit : Int, probabilities : Array[Double], loss : Double }
export record Metrics { loss : Double, correct : Int, count : Int }

export def create(seed : Int) : Classifier {
    val initialization = random.generator(seed);
    val first = zeros[F64, 784, 256]() |> init.xavier_uniform(initialization);
    val second = zeros[F64, 256, 10]() |> init.xavier_uniform(initialization);
    return Classifier(first, zeros[F64, 256](), second, zeros[F64, 10]());
}
export def optimizer() : Optimizer {
    return Optimizer(zeros[F64, 784, 256](), zeros[F64, 256](), zeros[F64, 256, 10](), zeros[F64, 10]());
}
export def forward(classifier : Classifier, inputs : Tensor[F64, _, 784]) : Tensor[F64, _, 10] {
    return inputs |> linear(classifier.input_weights,classifier.hidden_bias) |> sigmoid |> linear(classifier.output_weights,classifier.output_bias);
}
export def predict(classifier : Classifier, values : Array[Double], label : Int) : Prediction {
    if (values.length() != 784 or label < 0 or label > 9) { util.fail("invalid classifier input"); }
    val batch = from_array[F64, 1, 784](values);
    val logits = forward(classifier, batch);
    val probabilities = logits.softmax().to_array();
    return Prediction(argmax(logits), probabilities, logits.cross_entropy([label]));
}

# The same functional forward is used for training and inference. Each batch
# records its actual Tensor operations, then computes every gradient together.
export def learn_batch(classifier : Classifier, state : Optimizer, inputs : Tensor[F64, _, 784], labels : Array[Int], rate : Double) : Metrics {
    var logits : Tensor[F64, _, 10] = zeros[F64, 0, 10]();
    def objective(tape : ad.Tape) : Tensor[F64] {
        ad.watch(tape,classifier.input_weights);
        ad.watch(tape,classifier.hidden_bias);
        ad.watch(tape,classifier.output_weights);
        ad.watch(tape,classifier.output_bias);
        logits = forward(classifier,inputs);
        return logits.cross_entropy_tensor(labels);
    }
    val pass = ad.record(objective);
    ad.backward(pass);
    val metrics = Metrics(pass.value.get(),logits.correct_count(labels),labels.length());
    classifier.input_weights.sgd_step(ad.grad(pass,classifier.input_weights),state.input_velocity,rate,0.9);
    classifier.hidden_bias.sgd_step(ad.grad(pass,classifier.hidden_bias),state.hidden_velocity,rate,0.9);
    classifier.output_weights.sgd_step(ad.grad(pass,classifier.output_weights),state.output_velocity,rate,0.9);
    classifier.output_bias.sgd_step(ad.grad(pass,classifier.output_bias),state.bias_velocity,rate,0.9);
    ad.close(pass);
    return metrics;
}

def label_slice(dataset : data.Dataset, start : Int, count : Int) : Array[Int] {
    val labels = new Array[Int](count, 0);
    for (i in 0:count) { labels[i] = dataset.labels[start+i]; }
    return labels;
}
export def evaluate(classifier : Classifier, dataset : data.Dataset) : Metrics {
    var total = 0.0; var correct = 0; var position = 0;
    while (position < dataset.count) {
        var count = dataset.count-position; if (count > 128) { count = 128; }
        val labels = label_slice(dataset, position, count);
        val logits = forward(classifier, dataset.features.slice_rows(position, count));
        total += logits.cross_entropy(labels)*cvtDouble(count);
        correct += logits.correct_count(labels); position += count;
    }
    return Metrics(total/cvtDouble(dataset.count), correct, dataset.count);
}
export def train_epoch(classifier : Classifier, state : Optimizer, dataset : data.Dataset, rate : Double, shuffle : random.Generator, batch_size : Int) : Metrics {
    if (batch_size <= 0) { util.fail("batch size must be positive"); }
    val order = random.randperm(shuffle, dataset.count);
    var loss = 0.0; var correct = 0; var position = 0;
    while (position < dataset.count) {
        var count = dataset.count-position; if (count > batch_size) { count = batch_size; }
        val indices = new Array[Int](count, 0); val labels = new Array[Int](count, 0);
        for (i in 0:count) { indices[i] = order[position+i]; labels[i] = dataset.labels[indices[i]]; }
        val inputs = dataset.features.gather_rows(indices);
        val result = learn_batch(classifier, state, inputs, labels, rate);
        loss += result.loss*cvtDouble(count); correct += result.correct; position += count;
    }
    return Metrics(loss/cvtDouble(dataset.count), correct, dataset.count);
}

# Checkpoint keys and weight layout match a PyTorch fc1/fc2 Linear network.
def parameters(classifier:Classifier):Array[tensor.Parameter] {
    return [tensor.parameter("fc1.weight",classifier.input_weights.transpose()),
        tensor.parameter("fc1.bias",classifier.hidden_bias),
        tensor.parameter("fc2.weight",classifier.output_weights.transpose()),
        tensor.parameter("fc2.bias",classifier.output_bias)];
}
export def state_dict(classifier:Classifier):tensor.StateDict { return tensor.state_dict(parameters(classifier)); }
export def load_state_dict(classifier:Classifier,state:tensor.StateDict):Unit { tensor.load_state_dict(parameters(classifier),state); }
export def save(classifier:Classifier,path:String):Unit { tensor.save(state_dict(classifier),path); }
export def load(path:String):Classifier {
    val classifier=Classifier(zeros[F64,784,256](),zeros[F64,256](),zeros[F64,256,10](),zeros[F64,10]());
    load_state_dict(classifier,tensor.load(path));return classifier;
}
