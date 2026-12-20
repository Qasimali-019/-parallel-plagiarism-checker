import random, os, string
random.seed(5)
os.makedirs("data", exist_ok=True)
vocab = ["".join(random.choice(string.ascii_lowercase) for _ in range(random.randint(3,9))) for _ in range(1500)]
header = [random.choice(vocab) for _ in range(300)]      # the shared question text
docs = [header + [random.choice(vocab) for _ in range(150)] for _ in range(50)]
for k in range(3):                                       # file 20+k copies file k's own part, 10% changed
    own = list(docs[k][300:])
    own = [random.choice(vocab) if random.random() < 0.10 else w for w in own]
    docs[20 + k] = header + own
for i, d in enumerate(docs):
    open("data/doc_%03d.txt" % i, "w").write(" ".join(d) + "\n")